/*
 * axis-def-source.c - the definition of a direct source of books: reading
 * and judging it, its search, and the steps by which a file is fetched
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "indexer/def/axis-def-source.h"

#include <string.h>

#include "core/axis-http-blank.h"
#include "download/axis-download-model.h"
#include "indexer/def/axis-def-filter.h"
#include "indexer/def/axis-def-private.h"
#include "indexer/def/axis-def-yaml.h"

/* What the reader takes for the site of a source whose host is a setting:
 * no address that a definition writes out can be on it. */
#define NO_HOST "host.invalid"

/* How much of an answer that came in place of a redirect is looked at: it may
 * be anything, a whole book too. */
#define LOOK_BYTES (64 * 1024)

#define HOUR_S 3600

/* ── Freeing ────────────────────────────────────────────────────── */

static void
answer_free(AxisDefSourceAnswer *answer)
{
	g_free(answer->field);
	g_free(answer->is);
	g_free(answer->has);
	g_free(answer);
}

static void
step_free(AxisDefSourceStep *step)
{
	g_free(step->host);
	g_free(step->path);
	g_free(step->address);
	g_free(step->redirect);
	g_free(step->expect);
	g_ptr_array_unref(step->inputs);
	g_ptr_array_unref(step->reads);
	g_free(step);
}

void
axis_def_source_free(AxisDefSource *source)
{
	if (source == NULL)
		return;
	axis_def_free(source->def);
	g_free(source->terms_address);
	g_free(source->terms_says);
	g_ptr_array_unref(source->hosts);
	g_ptr_array_unref(source->contacts);
	g_free(source->host_help);
	g_free(source->host_status);
	g_free(source->host_status_says);
	g_free(source->key_label);
	g_free(source->key_page);
	g_ptr_array_unref(source->steps);
	g_ptr_array_unref(source->answers);
	axis_def_block_free(source->quota_left);
	axis_def_block_free(source->quota_day);
	g_free(source);
}

void
axis_def_source_result_free(AxisDefSourceResult *result)
{
	if (result == NULL)
		return;
	g_free(result->title);
	g_free(result->authors);
	g_free(result->language);
	g_free(result->format);
	g_free(result->md5);
	g_free(result->sha1);
	g_free(result->sha256);
	g_free(result->isbn);
	g_free(result->id);
	g_clear_pointer(&result->fields, g_hash_table_unref);
	g_free(result);
}

void
axis_def_source_request_clear(AxisDefSourceRequest *request)
{
	g_clear_pointer(&request->host, g_free);
	if (request->path != NULL)
		memset(request->path, 0, strlen(request->path));
	g_clear_pointer(&request->path, g_free);
	request->file = FALSE;
	request->bare = FALSE;
	request->redirect = FALSE;
}

/* ── Words ──────────────────────────────────────────────────────── */

const gchar *
axis_def_source_kind_label(AxisDefSourceKind kind)
{
	switch (kind) {
	case AXIS_DEF_SOURCE_PUBLIC_DOMAIN:
		return "Public domain";
	case AXIS_DEF_SOURCE_MEMBERS:
		return "Interface for members";
	default:
		return "Other";
	}
}

const gchar *
axis_def_source_terms_label(AxisDefSourceTerms terms)
{
	switch (terms) {
	case AXIS_DEF_SOURCE_PERMITTED:
		return "Its terms permit automated clients.";
	case AXIS_DEF_SOURCE_ROUTE:
		return "Its terms permit automated clients by a stated route, which this definition takes.";
	case AXIS_DEF_SOURCE_NOT_PERMITTED:
		return "Its terms do not permit automated clients.";
	default:
		return "Its terms do not say whether automated clients are permitted.";
	}
}

/* ── Reading the definition ─────────────────────────────────────── */

/* One of @names, by its index; -1 for another word or none. */
static gint
word_of(
	const AxisYamlNode *node,
	const gchar *const *names
){
	const gchar *text = axis_yaml_text(node);
	gint i;

	for (i = 0; text != NULL && names[i] != NULL; i++) {
		if (strcmp(names[i], text) == 0)
			return i;
	}
	return -1;
}

/* A whole number of @minimum to @maximum at @node, @fallback when there is
 * none; a need for anything else. */
static guint
number_of(
	AxisDef            *def,
	const AxisYamlNode *node,
	guint               minimum,
	guint               maximum,
	guint               fallback,
	const gchar        *what
){
	const gchar *text = axis_yaml_text(node);
	guint64 value;

	if (node == NULL)
		return fallback;
	if (text != NULL && text[0] != '\0' && strlen(text) <= 9 && strspn(text, "0123456789") == strlen(text)) {
		value = g_ascii_strtoull(text, NULL, 10);
		if (value >= minimum && value <= maximum)
			return (guint)value;
	}
	{
		g_autofree gchar *need = g_strdup_printf("%s that is a whole number from %u to %u", what, minimum, maximum);

		axis_def_add_need(def, FALSE, need);
	}
	return fallback;
}

gchar *
axis_def_source_host_clean(
	const gchar  *text,
	gchar       **problem
){
	g_autofree gchar *lower = NULL;
	g_autofree gchar *name = NULL;
	const gchar *colon;
	const gchar *p;
	gboolean dot = FALSE;
	guint64 port = 0;

	if (problem != NULL)
		*problem = NULL;
	lower = g_strstrip(g_ascii_strdown(text != NULL ? text : "", -1));
	colon = strchr(lower, ':');
	name = colon != NULL ? g_strndup(lower, (gsize)(colon - lower)) : g_strdup(lower);
	if (colon != NULL) {
		if (colon[1] != '\0' && strlen(colon + 1) <= 5 && strspn(colon + 1, "0123456789") == strlen(colon + 1))
			port = g_ascii_strtoull(colon + 1, NULL, 10);
		if (port < 1 || port > 65535)
			goto bad;
	}
	if (name[0] == '\0' || strlen(name) > 200 || !g_ascii_isalnum(name[0]) || !g_ascii_isalnum(name[strlen(name) - 1]))
		goto bad;
	for (p = name; *p != '\0'; p++) {
		if (*p == '.') {
			/* No empty label, and none that begins or ends with a dash. */
			if (p[1] == '.' || p[1] == '-' || p[-1] == '-')
				goto bad;
			dot = TRUE;
		} else if (!g_ascii_isalnum(*p) && *p != '-') {
			goto bad;
		}
	}
	if (!dot)
		goto bad;
	return port != 0 && port != 443 ? g_strdup_printf("%s:%u", name, (guint)port) : g_steal_pointer(&name);
bad:
	if (problem != NULL)
		*problem = g_strdup("cannot be used: a name is made of letters, digits, dots and dashes, has a dot in it, and may "
			"end with a port, such as books.example.org");
	return NULL;
}

/* Whether @text is the address of a page that a person may be sent to: https,
 * with a host and no name or password in it. */
static gboolean
is_page(const gchar *text)
{
	g_autoptr(GUri) uri = g_uri_parse(text, G_URI_FLAGS_NONE, NULL);

	return uri != NULL && g_uri_get_host(uri) != NULL && g_uri_get_host(uri)[0] != '\0' &&
		g_ascii_strcasecmp(g_uri_get_scheme(uri), "https") == 0 && g_uri_get_userinfo(uri) == NULL;
}

static void
read_terms(
	AxisDefSource      *source,
	const AxisYamlNode *terms
){
	static const gchar *const keys[] = { "address", "automated", "says", NULL };
	static const gchar *const words[] = { "permitted", "route", "not-stated", "not-permitted", NULL };
	const gchar *address = axis_yaml_text(axis_yaml_get(terms, "address"));
	const gchar *says = axis_yaml_text(axis_yaml_get(terms, "says"));
	gint word = word_of(axis_yaml_get(terms, "automated"), words);

	source->terms = AXIS_DEF_SOURCE_NOT_STATED;
	if (terms == NULL || terms->kind != AXIS_YAML_MAP) {
		axis_def_add_need(source->def, FALSE, "its terms (terms.address and terms.automated)");
		return;
	}
	axis_def_check_keys(source->def, terms, keys, "terms");
	if (word < 0)
		axis_def_add_need(source->def, FALSE, "terms.automated that is permitted, route, not-stated or not-permitted");
	else
		source->terms = (AxisDefSourceTerms)word;
	if (says != NULL)
		source->terms_says = axis_def_clean_text(says, 500);
	/* A page of the source's, or a path on the host that is set.  A source
	 * that states no terms may have no page of them. */
	if (address != NULL && strlen(address) <= 512 && (address[0] == '/' ? address[1] != '/' : is_page(address)))
		source->terms_address = axis_def_clean_text(address, 512);
	if (source->terms_address == NULL && (address != NULL || source->terms != AXIS_DEF_SOURCE_NOT_STATED))
		axis_def_add_need(source->def, FALSE, "the address of its terms (https)");
}

/* The page of somebody else that says which of the source's hosts answer: Axis
 * shows a link to it, and asks it nothing. */
static void
read_host_status(
	AxisDefSource      *source,
	const AxisYamlNode *status
){
	static const gchar *const keys[] = { "address", "says", NULL };
	const gchar *address = axis_yaml_text(axis_yaml_get(status, "address"));
	const gchar *says = axis_yaml_text(axis_yaml_get(status, "says"));

	if (status == NULL)
		return;
	if (address == NULL || strlen(address) > 512 || !is_page(address)) {
		axis_def_add_need(source->def, FALSE, "the address of its host-status (https)");
		return;
	}
	axis_def_check_keys(source->def, status, keys, "host-status");
	source->host_status = axis_def_clean_text(address, 512);
	if (says != NULL)
		source->host_status_says = axis_def_clean_text(says, 300);
}

static void
read_hosts(
	AxisDefSource      *source,
	const AxisYamlNode *root
){
	const AxisYamlNode *hosts = axis_yaml_get(root, "hosts");
	const AxisYamlNode *host = axis_yaml_get(root, "host");
	const gchar *help = axis_yaml_text(axis_yaml_get(root, "host-help"));
	AxisDef *def = source->def;
	guint i;

	if (help != NULL)
		source->host_help = axis_def_clean_text(help, 500);
	read_host_status(source, axis_yaml_get(root, "host-status"));
	if (host != NULL) {
		if (g_strcmp0(axis_yaml_text(host), "setting") == 0 && hosts == NULL)
			source->host_setting = TRUE;
		else
			axis_def_add_need(def, FALSE, "either \"host: setting\" or a list of hosts");
	}
	for (i = 0; hosts != NULL && hosts->kind == AXIS_YAML_SEQ && i < axis_yaml_length(hosts); i++) {
		g_autofree gchar *clean = axis_def_source_host_clean(axis_yaml_text(axis_yaml_at(hosts, i)), NULL);

		if (clean == NULL || source->hosts->len >= AXIS_DEF_SOURCE_MAX_HOSTS) {
			axis_def_add_need(def, FALSE, clean == NULL ? "hosts that are names alone (books.example.org)" :
				"fewer hosts");
			break;
		}
		g_ptr_array_add(source->hosts, g_steal_pointer(&clean));
	}
	if (!source->host_setting && source->hosts->len == 0)
		axis_def_add_need(def, FALSE, "the hosts it may reach");
	/* The reader checks an address that a search's path writes out against
	 * the definition's links. */
	if (source->hosts->len == 0)
		g_ptr_array_add(def->links, g_strdup("https://" NO_HOST "/"));
	for (i = 0; i < source->hosts->len; i++)
		g_ptr_array_add(def->links, g_strdup_printf("https://%s/", (const gchar *)g_ptr_array_index(source->hosts, i)));
}

static void
read_limits(
	AxisDefSource      *source,
	const AxisYamlNode *limits
){
	static const gchar *const keys[] = { "searches", "fetches", "wait", NULL };
	static const gchar *const each[] = { "minute", "day", NULL };
	const AxisYamlNode *searches = axis_yaml_get(limits, "searches");
	const AxisYamlNode *fetches = axis_yaml_get(limits, "fetches");
	AxisDef *def = source->def;

	axis_def_check_keys(def, limits, keys, "limits");
	axis_def_check_keys(def, searches, each, "limits.searches");
	axis_def_check_keys(def, fetches, each, "limits.fetches");
	source->searches_minute = number_of(def, axis_yaml_get(searches, "minute"), 1, AXIS_DEF_SOURCE_MAX_MINUTE,
		AXIS_DEF_SOURCE_SEARCHES_MINUTE, "limits.searches.minute");
	source->searches_day = number_of(def, axis_yaml_get(searches, "day"), 1, AXIS_DEF_SOURCE_MAX_DAY,
		AXIS_DEF_SOURCE_SEARCHES_DAY, "limits.searches.day");
	source->fetches_minute = number_of(def, axis_yaml_get(fetches, "minute"), 1, AXIS_DEF_SOURCE_MAX_MINUTE,
		AXIS_DEF_SOURCE_FETCHES_MINUTE, "limits.fetches.minute");
	source->fetches_day = number_of(def, axis_yaml_get(fetches, "day"), 1, AXIS_DEF_SOURCE_MAX_DAY,
		AXIS_DEF_SOURCE_FETCHES_DAY, "limits.fetches.day");
	source->wait_s = number_of(def, axis_yaml_get(limits, "wait"), 0, AXIS_DEF_SOURCE_MAX_WAIT_S,
		AXIS_DEF_SOURCE_WAIT_S, "limits.wait");
}

guint
axis_def_source_longest_wait(const AxisDefSource *source)
{
	guint paths = source->def->paths->len;

	return paths > 1 ? MIN(AXIS_DEF_SOURCE_MAX_SLEEP_S / (paths - 1), AXIS_DEF_SOURCE_MAX_WAIT_S) : AXIS_DEF_SOURCE_MAX_WAIT_S;
}

/* Whether a text or a key at or under @node names the source's key. */
static gboolean
names_key(const AxisYamlNode *node)
{
	const gchar *text = axis_yaml_text(node);
	guint i;

	if (text != NULL)
		return strstr(text, ".Config.key") != NULL;
	for (i = 0; i < axis_yaml_length(node); i++) {
		const gchar *key = node->kind == AXIS_YAML_MAP ? axis_yaml_key_at(node, i) : NULL;

		if ((key != NULL && strstr(key, ".Config.key") != NULL) || names_key(axis_yaml_at(node, i)))
			return TRUE;
	}
	return FALSE;
}

/* What a direct source's search has beyond an indexer's: a field that tells
 * its files apart at every search, no more fields than are kept, the key in
 * none of them, and an end in good time. */
static void
check_search(
	AxisDefSource      *source,
	const AxisYamlNode *search
){
	static const gchar *const lasting[] = { "id", "md5", "sha1", "sha256" };
	AxisDef *def = source->def;
	gboolean told = FALSE;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(lasting); i++)
		told = told || axis_def_field(def, lasting[i]) != NULL;
	if (!told)
		axis_def_add_need(def, FALSE, "a search field that names the file for good: \"id\", or its md5, sha1 or sha256");
	if (axis_yaml_length(axis_yaml_get(search, "fields")) > AXIS_DEF_SOURCE_MAX_FIELDS) {
		g_autofree gchar *need = g_strdup_printf("fewer search fields (at most %d)", AXIS_DEF_SOURCE_MAX_FIELDS);

		axis_def_add_need(def, FALSE, need);
	}
	if (names_key(axis_yaml_get(search, "rows")) || names_key(axis_yaml_get(search, "fields")))
		axis_def_add_need(def, TRUE, "it puts the key into what its search finds, which Axis does not do");
	if (source->wait_s > axis_def_source_longest_wait(source)) {
		g_autofree gchar *need = g_strdup_printf("a search that waits at most %d seconds in all between its own requests",
			AXIS_DEF_SOURCE_MAX_SLEEP_S);

		axis_def_add_need(def, FALSE, need);
	}
}

static void
read_key(
	AxisDefSource      *source,
	const AxisYamlNode *key
){
	static const gchar *const keys[] = { "label", "page", "paid", NULL };
	const gchar *page = axis_yaml_text(axis_yaml_get(key, "page"));

	if (key == NULL)
		return;
	source->takes_key = TRUE;
	if (key->kind != AXIS_YAML_MAP) {
		axis_def_add_need(source->def, FALSE, "a key with its label and its page");
		return;
	}
	axis_def_check_keys(source->def, key, keys, "key");
	source->key_label = axis_def_clean_text(axis_yaml_text(axis_yaml_get(key, "label")), 60);
	if (source->key_label[0] == '\0') {
		g_free(source->key_label);
		source->key_label = g_strdup("Key");
	}
	if (page != NULL && page[0] == '/' && page[1] != '/' && axis_indexer_path_ok(page, ""))
		source->key_page = g_strdup(page);
	else if (page != NULL)
		axis_def_add_need(source->def, FALSE, "key.page that is a path of the source");
	(void)axis_yaml_get_bool(axis_yaml_get(key, "paid"), &source->key_paid);
}

/* A value's name: 1 to 32 small letters, digits, '-' and '_'. */
static gboolean
name_ok(const gchar *name)
{
	return name != NULL && name[0] != '\0' && strlen(name) <= 32 &&
		strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789-_") == strlen(name);
}

static gboolean
has_host(
	const AxisDefSource *source,
	const gchar         *host
){
	guint i;

	for (i = 0; i < source->hosts->len; i++) {
		if (strcmp(g_ptr_array_index(source->hosts, i), host) == 0)
			return TRUE;
	}
	return FALSE;
}

gboolean
axis_def_source_same_hosts(
	const AxisDefSource *a,
	const AxisDefSource *b
){
	guint i;

	if (a->host_setting != b->host_setting)
		return FALSE;
	for (i = 0; i < a->hosts->len; i++) {
		if (!has_host(b, g_ptr_array_index(a->hosts, i)))
			return FALSE;
	}
	for (i = 0; i < b->hosts->len; i++) {
		if (!has_host(a, g_ptr_array_index(b->hosts, i)))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_def_source_tells_contact(
	const AxisDefSource *source,
	const gchar         *host
){
	guint i;

	for (i = 0; i < source->contacts->len; i++) {
		if (host == NULL || strcmp(g_ptr_array_index(source->contacts, i), host) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The hosts that ask for a contact address: of the definition's own list, each
 * by its name, since a person's address goes there. */
static void
read_contacts(
	AxisDefSource      *source,
	const AxisYamlNode *contact
){
	guint i;

	if (contact == NULL)
		return;
	for (i = 0; contact->kind == AXIS_YAML_SEQ && i < axis_yaml_length(contact); i++) {
		g_autofree gchar *clean = axis_def_source_host_clean(axis_yaml_text(axis_yaml_at(contact, i)), NULL);

		if (clean == NULL || !has_host(source, clean)) {
			axis_def_add_need(source->def, TRUE, "it sends a contact address to a host that is not among its hosts, which "
				"Axis does not do");
			return;
		}
		if (!axis_def_source_tells_contact(source, clean))
			g_ptr_array_add(source->contacts, g_steal_pointer(&clean));
	}
	if (source->contacts->len == 0)
		axis_def_add_need(source->def, FALSE, "a list of those of its hosts that ask for a contact address (contact)");
}

static void
read_steps(
	AxisDefSource      *source,
	const AxisYamlNode *fetch
){
	static const gchar *const keys[] = { "host", "path", "address", "any-host", "redirect", "inputs", "response", "expect",
		"read", NULL };
	g_autoptr(GHashTable) known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	const gchar *redirect = NULL;	/* the step before's */
	AxisDef *def = source->def;
	guint n = axis_yaml_length(fetch);
	gboolean key_read = FALSE;
	guint i;
	guint k;

	if (fetch == NULL || fetch->kind != AXIS_YAML_SEQ || n == 0 || n > AXIS_DEF_SOURCE_MAX_STEPS) {
		axis_def_add_need(def, FALSE, n > AXIS_DEF_SOURCE_MAX_STEPS ? "fewer fetch steps" : "the steps that fetch a file "
			"(fetch)");
		return;
	}
	for (i = 0; i < n; i++) {
		const AxisYamlNode *item = axis_yaml_at(fetch, i);
		const AxisYamlNode *read = axis_yaml_get(item, "read");
		gboolean last = i + 1 == n;
		AxisDefSourceStep *step = g_new0(AxisDefSourceStep, 1);

		step->reads = g_ptr_array_new_with_free_func((GDestroyNotify)axis_def_block_free);
		if (item->kind != AXIS_YAML_MAP) {
			step->inputs = g_ptr_array_new_with_free_func((GDestroyNotify)axis_def_pair_free);
			axis_def_add_need(def, FALSE, "fetch steps that are maps");
			g_ptr_array_add(source->steps, step);
			continue;
		}
		axis_def_check_keys(def, item, keys, "a fetch step");
		step->path = g_strdup(axis_yaml_text(axis_yaml_get(item, "path")));
		step->address = g_strdup(axis_yaml_text(axis_yaml_get(item, "address")));
		step->inputs = axis_def_read_pairs(def, axis_yaml_get(item, "inputs"));
		step->expect = g_strdup(axis_yaml_text(axis_yaml_get(item, "expect")));
		step->redirect = g_strdup(axis_yaml_text(axis_yaml_get(item, "redirect")));
		(void)axis_yaml_get_bool(axis_yaml_get(item, "any-host"), &step->any_host);
		axis_def_read_response(def, axis_yaml_get(item, "response"), &step->response);
		if (axis_yaml_get(item, "host") != NULL) {
			step->host = axis_def_source_host_clean(axis_yaml_text(axis_yaml_get(item, "host")), NULL);
			if (step->host == NULL || !has_host(source, step->host))
				axis_def_add_need(def, TRUE, "it fetches from a host that is not among its hosts, which Axis does not do");
		}
		if ((step->path == NULL) == (step->address == NULL))
			axis_def_add_need(def, FALSE, "a fetch step with a path, or an address that an earlier step read, one of the "
				"two");
		if (step->path != NULL && (strstr(step->path, "://") != NULL || g_str_has_prefix(step->path, "//")))
			axis_def_add_need(def, TRUE, "a fetch step writes out an address, where it names its host and a path");
		if (step->address != NULL && (!g_hash_table_contains(known, step->address) || step->host != NULL ||
		    step->inputs->len > 0))
			axis_def_add_need(def, FALSE, "a fetch step's address that an earlier step reads, alone");
		if (step->any_host && (step->address == NULL || !last))
			axis_def_add_need(def, TRUE, "it leaves its hosts for something else than the file whose address an answer "
				"gave, which Axis does not do");
		/* (Such an address may be anyone's: the key is not read into it.) */
		if (step->any_host && key_read)
			axis_def_add_need(def, TRUE, "it reads the key into an address that may leave its hosts, which Axis does not do");
		key_read = key_read || names_key(read);
		/* Where a redirect leads is the file's address and no other's. */
		if (axis_yaml_get(item, "redirect") != NULL && (i + 2 != n || !name_ok(step->redirect)))
			axis_def_add_need(def, FALSE, "a redirect that the fetch step before the last expects, with a name in small "
				"letters");
		if (redirect != NULL && g_strcmp0(step->address, redirect) != 0)
			axis_def_add_need(def, FALSE, "a last fetch step that asks the address which the redirect before it leads to");
		redirect = step->redirect;
		axis_def_check_one_template(def, step->path);
		for (k = 0; k < step->inputs->len; k++)
			axis_def_check_one_template(def, ((const AxisDefPair *)g_ptr_array_index(step->inputs, k))->value);
		if (last) {
			if (read != NULL || step->expect != NULL || axis_yaml_get(item, "response") != NULL)
				axis_def_add_need(def, FALSE, "a last fetch step that answers the file and reads nothing");
		} else if (step->redirect != NULL) {
			if (read != NULL || step->expect != NULL || axis_yaml_get(item, "response") != NULL)
				axis_def_add_need(def, FALSE, "a fetch step that expects a redirect and reads nothing else");
			g_hash_table_add(known, g_strdup(step->redirect));
		} else {
			if (step->expect == NULL || step->expect[0] == '\0')
				axis_def_add_need(def, FALSE, "what every answer of a fetch step has (expect)");
			else
				axis_def_check_one_selector(def, step->expect, step->response);
			if (read == NULL || read->kind != AXIS_YAML_MAP || axis_yaml_length(read) > AXIS_DEF_SOURCE_MAX_READS)
				axis_def_add_need(def, FALSE, "what a fetch step reads (read)");
			for (k = 0; read != NULL && read->kind == AXIS_YAML_MAP && k < axis_yaml_length(read) &&
			     k < AXIS_DEF_SOURCE_MAX_READS; k++) {
				const gchar *name = axis_yaml_key_at(read, k);
				AxisDefBlock *block = axis_def_read_block(def, name, axis_yaml_at(read, k), "a value a fetch step reads");

				if (!name_ok(name))
					axis_def_add_need(def, FALSE, "names of values in small letters");
				axis_def_check_one_block(def, block, step->response);
				g_ptr_array_add(step->reads, block);
				g_hash_table_add(known, g_strdup(name));
			}
		}
		g_ptr_array_add(source->steps, step);
	}
}

/* The first step that reads its answer, or %NULL. */
static const AxisDefSourceStep *
first_reading(const AxisDefSource *source)
{
	guint i;

	for (i = 0; i + 1 < source->steps->len; i++) {
		const AxisDefSourceStep *step = g_ptr_array_index(source->steps, i);

		if (step->redirect == NULL)
			return step;
	}
	return NULL;
}

/* How the answers of a source are read: as its first step that reads one,
 * or its search. */
static AxisDefResponse
answers_form(const AxisDefSource *source)
{
	const AxisDefSourceStep *step = first_reading(source);

	if (step != NULL)
		return step->response;
	if (source->def->paths->len > 0)
		return ((const AxisDefPath *)g_ptr_array_index(source->def->paths, 0))->response;
	return AXIS_DEF_HTML;
}

static void
read_answers(
	AxisDefSource      *source,
	const AxisYamlNode *answers
){
	static const gchar *const keys[] = { "status", "field", "is", "has", "means", NULL };
	static const gchar *const words[] = { "key-refused", "quota-spent", "file-unknown", NULL };
	AxisDef *def = source->def;
	guint i;

	if (answers == NULL)
		return;
	if (answers->kind != AXIS_YAML_SEQ || axis_yaml_length(answers) > AXIS_DEF_SOURCE_MAX_ANSWERS) {
		axis_def_add_need(def, FALSE, "a short list of what its answers mean (answers)");
		return;
	}
	for (i = 0; i < axis_yaml_length(answers); i++) {
		const AxisYamlNode *item = axis_yaml_at(answers, i);
		gint means = word_of(axis_yaml_get(item, "means"), words);
		AxisDefSourceAnswer *answer;

		if (item->kind != AXIS_YAML_MAP || means < 0) {
			axis_def_add_need(def, FALSE, "answers that mean key-refused, quota-spent or file-unknown");
			continue;
		}
		axis_def_check_keys(def, item, keys, "answers");
		answer = g_new0(AxisDefSourceAnswer, 1);
		answer->status = (gint)number_of(def, axis_yaml_get(item, "status"), 200, 599, 0, "answers.status");
		answer->field = g_strdup(axis_yaml_text(axis_yaml_get(item, "field")));
		answer->is = g_strdup(axis_yaml_text(axis_yaml_get(item, "is")));
		answer->has = g_strdup(axis_yaml_text(axis_yaml_get(item, "has")));
		answer->means = (AxisDefMeaning)(means + 1);
		if (answer->status == 0 && answer->field == NULL)
			axis_def_add_need(def, FALSE, "answers known by a status or a field");
		if (answer->field == NULL && (answer->is != NULL || answer->has != NULL))
			axis_def_add_need(def, FALSE, "the field that an answer's words are in");
		axis_def_check_one_selector(def, answer->field, answers_form(source));
		g_ptr_array_add(source->answers, answer);
	}
}

static void
read_quota(
	AxisDefSource      *source,
	const AxisYamlNode *quota
){
	static const gchar *const keys[] = { "left", "day", "renews", NULL };
	AxisDef *def = source->def;

	source->quota_renews_s = (gint64)number_of(def, axis_yaml_get(quota, "renews"), 1, 168, 24, "quota.renews (hours)") *
		HOUR_S;
	if (quota == NULL)
		return;
	axis_def_check_keys(def, quota, keys, "quota");
	if (axis_yaml_get(quota, "left") == NULL || first_reading(source) == NULL) {
		axis_def_add_need(def, FALSE, "quota.left, read from the answer of a fetch step before the file");
		return;
	}
	source->quota_left = axis_def_read_block(def, "left", axis_yaml_get(quota, "left"), "quota.left");
	axis_def_check_one_block(def, source->quota_left, answers_form(source));
	if (axis_yaml_get(quota, "day") != NULL) {
		source->quota_day = axis_def_read_block(def, "day", axis_yaml_get(quota, "day"), "quota.day");
		axis_def_check_one_block(def, source->quota_day, answers_form(source));
	}
}

gboolean
axis_def_source_is_books(
	const gchar  *data,
	gsize         length
){
	g_autoptr(AxisYamlNode) root = length <= AXIS_DEF_MAX_BYTES ? axis_yaml_parse(data, length, NULL) : NULL;

	return root != NULL && root->kind == AXIS_YAML_MAP && g_strcmp0(axis_yaml_text(axis_yaml_get(root, "source")), "books") == 0;
}

AxisDefSource *
axis_def_source_load(
	const gchar  *data,
	gsize         length,
	gchar       **problem
){
	static const gchar *const keys[] = { "id", "name", "description", "version", "source", "kind", "encoding", "terms",
		"hosts", "host", "host-help", "host-status", "contact", "limits", "key", "search", "takes", "fetch",
		"answers", "quota", NULL };
	static const gchar *const kinds[] = { "public-domain", "members", "other", NULL };
	g_autoptr(AxisYamlNode) root = NULL;
	g_autofree gchar *why = NULL;
	AxisDefSource *source;
	AxisDef *def;
	gint kind;

	if (problem != NULL)
		*problem = NULL;
	if (length > AXIS_DEF_MAX_BYTES) {
		if (problem != NULL)
			*problem = g_strdup("The file is larger than a definition can be.");
		return NULL;
	}
	root = axis_yaml_parse(data, length, &why);
	if (root == NULL) {
		if (problem != NULL)
			*problem = g_strdup_printf("It is not YAML that Axis reads (%s).", why != NULL ? why : "unknown");
		return NULL;
	}
	if (root->kind != AXIS_YAML_MAP || g_strcmp0(axis_yaml_text(axis_yaml_get(root, "source")), "books") != 0) {
		if (problem != NULL)
			*problem = g_strdup("It is not the definition of a direct source of books: it has no \"source: books\".");
		return NULL;
	}
	if (!axis_def_id_valid(axis_yaml_text(axis_yaml_get(root, "id"))) ||
	    axis_yaml_text(axis_yaml_get(root, "name")) == NULL) {
		if (problem != NULL)
			*problem = g_strdup("It is not the definition of a direct source: it has no id of letters, digits, dots and "
				"dashes, or no name.");
		return NULL;
	}

	source = g_new0(AxisDefSource, 1);
	source->def = def = axis_def_new_empty();
	source->hosts = g_ptr_array_new_with_free_func(g_free);
	source->contacts = g_ptr_array_new_with_free_func(g_free);
	source->steps = g_ptr_array_new_with_free_func((GDestroyNotify)step_free);
	source->answers = g_ptr_array_new_with_free_func((GDestroyNotify)answer_free);
	def->id = g_strdup(axis_yaml_text(axis_yaml_get(root, "id")));
	def->name = axis_def_clean_text(axis_yaml_text(axis_yaml_get(root, "name")), 60);
	if (def->name[0] == '\0') {
		g_free(def->name);
		def->name = g_strndup(def->id, 60);
	}
	def->description = axis_def_clean_text(axis_yaml_text(axis_yaml_get(root, "description")), 300);
	def->version = (gint)number_of(def, axis_yaml_get(root, "version"), 1, AXIS_DEF_MAX_VERSION, 0, "a version");
	axis_def_check_keys(def, root, keys, "the definition");
	if (axis_yaml_get(root, "encoding") != NULL &&
	    g_ascii_strcasecmp(axis_yaml_text(axis_yaml_get(root, "encoding")) != NULL ?
	        axis_yaml_text(axis_yaml_get(root, "encoding")) : "", "UTF-8") != 0)
		axis_def_add_need(def, FALSE, "an encoding other than UTF-8");
	kind = word_of(axis_yaml_get(root, "kind"), kinds);
	if (kind < 0)
		axis_def_add_need(def, FALSE, "a kind that is public-domain, members or other");
	source->kind = kind < 0 ? AXIS_DEF_SOURCE_OTHER : (AxisDefSourceKind)kind;
	read_terms(source, axis_yaml_get(root, "terms"));
	read_hosts(source, root);
	read_contacts(source, axis_yaml_get(root, "contact"));
	read_limits(source, axis_yaml_get(root, "limits"));
	read_key(source, axis_yaml_get(root, "key"));
	if (axis_yaml_get(root, "takes") != NULL) {
		source->takes_md5 = TRUE;
		if (g_strcmp0(axis_yaml_text(axis_yaml_get(root, "takes")), "md5") != 0 || axis_yaml_get(root, "search") != NULL)
			axis_def_add_need(def, FALSE, "either a search, or \"takes: md5\" for a source that is not searched");
	} else if (axis_yaml_get(root, "search") == NULL || axis_yaml_get(root, "search")->kind != AXIS_YAML_MAP) {
		axis_def_add_need(def, FALSE, "a search, or \"takes: md5\"");
	} else {
		axis_def_read_source_search(def, axis_yaml_get(root, "search"));
		check_search(source, axis_yaml_get(root, "search"));
	}
	read_steps(source, axis_yaml_get(root, "fetch"));
	read_answers(source, axis_yaml_get(root, "answers"));
	read_quota(source, axis_yaml_get(root, "quota"));
	axis_def_check_whole(def);
	return source;
}

/* ── Where it is run ────────────────────────────────────────────── */

GPtrArray *
axis_def_source_site_hosts(const AxisDefSourceSite *site)
{
	GPtrArray *hosts = g_ptr_array_new();
	guint i;

	if (site->source->host_setting) {
		if (site->host != NULL && site->host[0] != '\0')
			g_ptr_array_add(hosts, (gpointer)site->host);
		return hosts;
	}
	for (i = 0; i < site->source->hosts->len; i++)
		g_ptr_array_add(hosts, g_ptr_array_index(site->source->hosts, i));
	return hosts;
}

static void
set_problem(
	gchar       **problem,
	const gchar  *text
){
	if (problem != NULL && *problem == NULL)
		*problem = g_strdup(text);
}

/* The engine's site for one host of the source's. */
static gboolean
open_site(
	const AxisDefSourceSite *site,
	const gchar             *host,
	AxisHttpOrigin          *origin,
	AxisDefSite             *out,
	gchar                  **problem
){
	g_autofree gchar *address = g_strconcat("https://", host, NULL);

	memset(out, 0, sizeof(*out));
	if (!axis_http_origin_parse(address, origin, NULL)) {
		set_problem(problem, "its host cannot be asked");
		return FALSE;
	}
	out->def = site->source->def;
	out->origin = origin;
	out->base_path = "";
	out->now_us = site->now_us;
	out->cancellable = site->cancellable;
	out->key = site->source->takes_key ? site->key : NULL;
	return TRUE;
}

/* What an answer whose fields are @values (one for each of the
 * definition's answers) and whose status is @status means. */
static AxisDefMeaning
means_of(
	const AxisDefSource *source,
	guint                status,
	gchar *const        *values
){
	guint i;

	for (i = 0; i < source->answers->len; i++) {
		const AxisDefSourceAnswer *answer = g_ptr_array_index(source->answers, i);
		const gchar *value = values != NULL ? values[i] : NULL;
		g_autofree gchar *folded = NULL;

		if (answer->status != 0 && (guint)answer->status != status)
			continue;
		if (answer->field == NULL)
			return answer->means;
		if (value == NULL || value[0] == '\0')
			continue;
		if (answer->is == NULL && answer->has == NULL)
			return answer->means;
		folded = g_utf8_casefold(value, -1);
		if (answer->is != NULL) {
			g_autofree gchar *is = g_utf8_casefold(answer->is, -1);

			if (strcmp(folded, is) != 0)
				continue;
		}
		if (answer->has != NULL) {
			g_autofree gchar *has = g_utf8_casefold(answer->has, -1);

			if (strstr(folded, has) == NULL)
				continue;
		}
		return answer->means;
	}
	return AXIS_DEF_MEANS_NOTHING;
}

/* The definition's answers' fields, as blocks (each borrowed's selector
 * copied); an answer without a field has one that reads nothing. */
static GPtrArray *
answer_blocks(
	const AxisDefSource *source,
	GPtrArray           *into
){
	guint i;

	for (i = 0; i < source->answers->len; i++) {
		const AxisDefSourceAnswer *answer = g_ptr_array_index(source->answers, i);
		AxisDefBlock *block = g_new0(AxisDefBlock, 1);

		block->name = g_strdup("");
		block->selector = g_strdup(answer->field);
		block->case_keys = g_ptr_array_new_with_free_func(g_free);
		block->case_values = g_ptr_array_new_with_free_func(g_free);
		block->filters = g_ptr_array_new();
		g_ptr_array_add(into, block);
	}
	return into;
}

static void
values_free(
	gchar **values,
	guint   n
){
	guint i;

	for (i = 0; i < n; i++)
		g_free(values[i]);
	g_free(values);
}

/* What @body means by the definition's answers, whatever else it is. */
static AxisDefMeaning
body_means(
	const AxisDefSourceSite *site,
	guint                    status,
	AxisDefResponse          response,
	const gchar             *body,
	gsize                    length
){
	const AxisDefSource *source = site->source;
	g_autoptr(GPtrArray) blocks = NULL;
	g_autoptr(AxisDefSearch) reader = NULL;
	AxisHttpOrigin origin;
	AxisDefMeaning means;
	AxisDefSite place;
	gchar **values;

	if (source->answers->len == 0)
		return AXIS_DEF_MEANS_NOTHING;
	if (body == NULL || length == 0 || !open_site(site, NO_HOST, &origin, &place, NULL))
		return means_of(source, status, NULL);
	reader = axis_def_reader_new(&place, NULL, NULL);
	axis_http_origin_clear(&origin);
	if (reader == NULL)
		return means_of(source, status, NULL);
	blocks = answer_blocks(source, g_ptr_array_new_with_free_func((GDestroyNotify)axis_def_block_free));
	values = g_new0(gchar *, blocks->len + 1);
	(void)axis_def_reader_values(reader, response, body, length, NULL, blocks, values, NULL);
	means = means_of(source, status, values);
	values_free(values, blocks->len);
	return means;
}

AxisDefMeaning
axis_def_source_meaning(
	const AxisDefSourceSite *site,
	guint                    status,
	const gchar             *body
){
	return body_means(site, status, answers_form(site->source), body, body != NULL ? strlen(body) : 0);
}

/* ── The search ─────────────────────────────────────────────────── */

struct _AxisDefSourceSearch
{
	AxisDefSourceSite  site;
	gchar             *isbn;
	AxisHttpOrigin     origin;
	AxisDefSearch     *search;
	GPtrArray         *results;	/* of the answer being read, borrowed */
};

/* @text's hexadecimal digits in lower case when it is @digits of them. */
static gchar *
hex_of(
	const gchar *text,
	gsize        digits
){
	gsize i;

	if (text == NULL || strlen(text) != digits)
		return NULL;
	for (i = 0; i < digits; i++) {
		if (!g_ascii_isxdigit(text[i]))
			return NULL;
	}
	return g_ascii_strdown(text, -1);
}

/* The ISBN of a field that may list several: the one that was asked for when
 * it is among them (a site that lists the print edition's and the ebook's
 * answered for the one), else the first. */
static gchar *
isbn_of(
	const gchar *text,
	const gchar *asked
){
	g_auto(GStrv) parts = NULL;
	g_autofree gchar *want = asked != NULL && asked[0] != '\0' ? axis_indexer_isbn13_of(asked) : NULL;
	gchar *first = NULL;
	guint i;

	if (text == NULL)
		return NULL;
	parts = g_strsplit_set(text, ",;/| ", 32);
	for (i = 0; parts[i] != NULL; i++) {
		gchar *isbn = parts[i][0] != '\0' ? axis_indexer_isbn13_of(parts[i]) : NULL;

		if (isbn == NULL)
			continue;
		if (want == NULL || strcmp(isbn, want) == 0) {
			g_free(first);
			return isbn;
		}
		if (first == NULL)
			first = isbn;
		else
			g_free(isbn);
	}
	return first;
}

static gint
year_of(const gchar *text)
{
	const gchar *p;

	for (p = text != NULL ? text : ""; *p != '\0'; p++) {
		if (g_ascii_isdigit(p[0]) && g_ascii_isdigit(p[1]) && g_ascii_isdigit(p[2]) && g_ascii_isdigit(p[3]) &&
		    !g_ascii_isdigit(p[4])) {
			gint year = (gint)g_ascii_strtoll(p, NULL, 10);

			return year >= 1000 && year <= 2200 ? year : 0;
		}
		if (g_ascii_isdigit(*p))
			p += strspn(p, "0123456789") - 1;
	}
	return 0;
}

/* A format's word without its dot, in lower case; NULL for none.  (Which
 * formats are a book's is not known here: the Books module's.) */
static gchar *
format_of(const gchar *text)
{
	g_autofree gchar *copy = g_strdup(text);
	g_autofree gchar *clean = NULL;

	if (copy == NULL)
		return NULL;
	clean = axis_indexer_text_clean(copy + strspn(copy, ". "), 20);
	return clean != NULL ? g_ascii_strdown(clean, -1) : NULL;
}

/* Whether a text of @result holds @key. */
static gboolean
holds_key(
	const AxisDefSourceResult *result,
	const gchar               *key
){
	const gchar *const texts[] = { result->title, result->authors, result->language, result->format, result->id,
		result->isbn };
	GHashTableIter iter;
	gpointer value;
	guint i;

	if (key == NULL)
		return FALSE;
	for (i = 0; i < G_N_ELEMENTS(texts); i++) {
		if (axis_http_holds_secret(texts[i], key, TRUE))
			return TRUE;
	}
	g_hash_table_iter_init(&iter, result->fields);
	while (g_hash_table_iter_next(&iter, NULL, &value)) {
		if (axis_http_holds_secret(value, key, TRUE))
			return TRUE;
	}
	return FALSE;
}

/* One row of an answer (AxisDefRowFunc). */
static gboolean
take_row(
	AxisDefSearch  *search,
	gpointer        data,
	const gchar   **why
){
	AxisDefSourceSearch *self = data;
	g_autofree gchar *title = axis_indexer_text_clean(axis_def_search_result(search, "title"),
		AXIS_INDEXER_NAME_MAX_CHARS);
	g_autofree gchar *md5 = hex_of(axis_def_search_result(search, "md5"), 32);
	g_autofree gchar *sha1 = hex_of(axis_def_search_result(search, "sha1"), 40);
	g_autofree gchar *sha256 = hex_of(axis_def_search_result(search, "sha256"), 64);
	const gchar *id = axis_def_search_result(search, "id");
	AxisDefSourceResult *result;
	GHashTableIter iter;
	gpointer value;

	if (title == NULL) {
		*why = "a title";
		return FALSE;
	}
	if (id != NULL && strlen(id) > AXIS_DEF_SOURCE_MAX_VALUE)
		id = NULL;
	/* Nothing would tell it from another file at the next search: left out,
	 * on purpose and not as a sign that the site changed (a field that must be
	 * there and is not is one, and never comes this far). */
	if (md5 == NULL && sha1 == NULL && sha256 == NULL && id == NULL)
		return FALSE;
	if (self->results->len >= AXIS_DEF_SOURCE_MAX_RESULTS)
		return FALSE;
	result = g_new0(AxisDefSourceResult, 1);
	result->title = g_steal_pointer(&title);
	result->authors = axis_indexer_text_clean(axis_def_search_result(search, "authors"), AXIS_INDEXER_NAME_MAX_CHARS);
	result->year = year_of(axis_def_search_result(search, "year"));
	result->language = axis_indexer_text_clean(axis_def_search_result(search, "language"), 40);
	result->format = format_of(axis_def_search_result(search, "format"));
	result->size_bytes = axis_def_parse_size(axis_def_search_result(search, "size"));
	if (result->size_bytes <= 0)
		result->size_bytes = -1;
	result->md5 = g_steal_pointer(&md5);
	result->sha1 = g_steal_pointer(&sha1);
	result->sha256 = g_steal_pointer(&sha256);
	result->id = g_strdup(id);
	result->isbn = isbn_of(axis_def_search_result(search, "isbn"), self->isbn);
	result->fields = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	axis_def_search_results(search, result->fields);
	g_hash_table_iter_init(&iter, result->fields);
	while (g_hash_table_iter_next(&iter, NULL, &value)) {
		if (strlen(value) > AXIS_DEF_SOURCE_MAX_VALUE)
			g_hash_table_iter_remove(&iter);
	}
	/* A row that gives the source's key back is no release of a book: left out,
	 * so that the key is in no list (add-books-module, 12.5).  (In any case of
	 * letters, as everywhere it is blanked out.) */
	if (holds_key(result, self->site.key)) {
		axis_def_source_result_free(result);
		return FALSE;
	}
	/* The MD5 as it was checked, for a source that takes it. */
	g_hash_table_replace(result->fields, g_strdup("md5"), g_strdup(result->md5 != NULL ? result->md5 : ""));
	g_ptr_array_add(self->results, result);
	return TRUE;
}

AxisDefSourceSearch *
axis_def_source_search_new(
	const AxisDefSourceSite  *site,
	const gchar              *title,
	const gchar              *author,
	const gchar              *isbn,
	gchar                   **problem
){
	g_autoptr(GPtrArray) hosts = NULL;
	AxisDefSourceSearch *self;
	AxisIndexerRequest request;
	AxisDefSite place;

	if (problem != NULL)
		*problem = NULL;
	if (!axis_def_usable(site->source->def) || site->source->takes_md5) {
		set_problem(problem, "its definition cannot be searched");
		return NULL;
	}
	hosts = axis_def_source_site_hosts(site);
	if (hosts->len == 0) {
		set_problem(problem, "its host is not set");
		return NULL;
	}
	self = g_new0(AxisDefSourceSearch, 1);
	self->site = *site;
	self->isbn = g_strdup(isbn != NULL ? isbn : "");
	if (!open_site(site, g_ptr_array_index(hosts, 0), &self->origin, &place, problem)) {
		g_free(self->isbn);
		g_free(self);
		return NULL;
	}
	place.isbn = self->isbn;
	axis_indexer_request_init(&request, AXIS_INDEXER_QUERY_BOOK);
	request.title = title;
	request.author = author;
	self->search = axis_def_search_new(&place, &request, problem);
	if (self->search == NULL) {
		axis_def_source_search_free(self);
		return NULL;
	}
	axis_def_search_set_row_func(self->search, take_row, self);
	return self;
}

void
axis_def_source_search_free(AxisDefSourceSearch *search)
{
	if (search == NULL)
		return;
	axis_def_search_free(search->search);
	axis_http_origin_clear(&search->origin);
	g_free(search->isbn);
	g_free(search);
}

guint
axis_def_source_search_n_requests(const AxisDefSourceSearch *search)
{
	return axis_def_search_n_requests(search->search);
}

const gchar *
axis_def_source_search_path(
	const AxisDefSourceSearch *search,
	guint                      index
){
	const AxisDefRequest *request = axis_def_search_request(search->search, index);

	return request != NULL ? request->path : NULL;
}

AxisDefVerdict
axis_def_source_search_read(
	AxisDefSourceSearch  *search,
	guint                 index,
	const gchar          *body,
	gsize                 length,
	GPtrArray            *results,
	AxisDefMeaning       *means,
	gchar               **problem
){
	const AxisDefRequest *request = axis_def_search_request(search->search, index);
	g_autoptr(GPtrArray) found = g_ptr_array_new_with_free_func((GDestroyNotify)axis_def_source_result_free);
	AxisIndexerOutcome outcome;
	AxisDefAnswerInfo info;
	guint i;

	*means = AXIS_DEF_MEANS_NOTHING;
	axis_indexer_outcome_init(&outcome);
	search->results = found;
	if (axis_def_search_read_full(search->search, index, body, length, NULL, &outcome, &info, problem)) {
		for (i = 0; i < found->len && results->len < AXIS_DEF_SOURCE_MAX_RESULTS; i++) {
			g_ptr_array_add(results, g_ptr_array_index(found, i));
			found->pdata[i] = NULL;
		}
	} else if (request != NULL && info.verdict != AXIS_DEF_ANSWER_CHALLENGE) {
		*means = body_means(&search->site, 200, request->response, body, length);
	}
	search->results = NULL;
	axis_indexer_outcome_clear(&outcome);
	return info.verdict;
}

/* @text with what a name's reader takes for a mark ("[", "(", " - ") made
 * plain, at most @max characters. */
static gchar *
name_part(
	const gchar *text,
	guint        max
){
	g_autofree gchar *copy = g_strdup(text);

	g_strdelimit(copy, "[](){}|", ' ');
	return axis_indexer_text_clean(copy, max);
}

gchar *
axis_def_source_result_name(
	const AxisDefSourceResult *result,
	const gchar               *tail
){
	GString *name = g_string_new(NULL);
	g_autofree gchar *title = name_part(result->title, 140);
	g_autofree gchar *authors = NULL;
	g_autofree gchar *format = result->format != NULL ? name_part(result->format, 20) : NULL;

	if (result->authors != NULL) {
		/* The first of several. */
		g_auto(GStrv) each = g_strsplit(result->authors, ";", 2);

		authors = name_part(each[0], 80);
	}
	if (authors != NULL)
		g_string_append_printf(name, "%s - ", authors);
	g_string_append(name, title != NULL ? title : "A book");
	if (result->year > 0)
		g_string_append_printf(name, " (%d)", result->year);
	if (result->language != NULL && strlen(result->language) == 2)
		g_string_append_printf(name, " [%s]", result->language);
	if (format != NULL)
		g_string_append_printf(name, " (%s)", format);
	if (tail != NULL && tail[0] != '\0')
		g_string_append_printf(name, " [%s]", tail);
	return g_string_free(name, FALSE);
}

/* ── The fetch ──────────────────────────────────────────────────── */

struct _AxisDefSourceFetch
{
	AxisDefSourceSite  site;
	GHashTable        *vars;	/* "Result.<name>", "Step.<name>" */
	guint              next;	/* the step asked next */
	gchar             *url;	/* what was asked last, a secret */
	gint64             quota_left;
	gint64             quota_day;
};

AxisDefSourceFetch *
axis_def_source_fetch_new(
	const AxisDefSourceSite  *site,
	GHashTable               *fields,
	gchar                   **problem
){
	AxisDefSourceFetch *self;
	GHashTableIter iter;
	gpointer key;
	gpointer value;

	if (problem != NULL)
		*problem = NULL;
	if (!axis_def_usable(site->source->def)) {
		set_problem(problem, "its definition cannot be used");
		return NULL;
	}
	self = g_new0(AxisDefSourceFetch, 1);
	self->site = *site;
	self->vars = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	self->quota_left = -1;
	self->quota_day = -1;
	g_hash_table_iter_init(&iter, fields);
	while (g_hash_table_iter_next(&iter, &key, &value))
		g_hash_table_replace(self->vars, g_strconcat("Result.", key, NULL), g_strdup(value));
	return self;
}

void
axis_def_source_fetch_free(AxisDefSourceFetch *fetch)
{
	if (fetch == NULL)
		return;
	g_hash_table_unref(fetch->vars);
	if (fetch->url != NULL)
		memset(fetch->url, 0, strlen(fetch->url));
	g_free(fetch->url);
	g_free(fetch);
}

static gboolean
listed(
	const GPtrArray *hosts,
	const gchar     *host
){
	guint i;

	for (i = 0; i < hosts->len; i++) {
		if (strcmp(g_ptr_array_index(hosts, i), host) == 0)
			return TRUE;
	}
	return FALSE;
}

/* A path and query as the HTTP client takes them. */
static gboolean
path_plain(const gchar *path)
{
	const gchar *p;

	if (path[0] != '/' || path[1] == '/' || strlen(path) > AXIS_HTTP_MAX_PATH_BYTES)
		return FALSE;
	for (p = path; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f || *p == '\\' || *p == '#')
			return FALSE;
	}
	return TRUE;
}

/* Whether @key is in @path, as it is or encoded. */
static gboolean
has_key(
	const gchar *path,
	const gchar *key
){
	g_autofree gchar *plain = NULL;

	if (key == NULL || key[0] == '\0')
		return FALSE;
	if (strstr(path, key) != NULL)
		return TRUE;
	plain = g_uri_unescape_string(path, NULL);
	return plain != NULL && strstr(plain, key) != NULL;
}

/* Whether @key is in @host, in any case of letters: a name is asked of a
 * resolver, and shown in the handshake. */
static gboolean
host_has_key(
	const gchar *host,
	const gchar *key
){
	g_autofree gchar *low_host = NULL;
	g_autofree gchar *low_key = NULL;

	if (key == NULL || key[0] == '\0')
		return FALSE;
	low_host = g_ascii_strdown(host, -1);
	low_key = g_ascii_strdown(key, -1);
	return strstr(low_host, low_key) != NULL;
}

/* The address @value that an answer gave, resolved against what was asked,
 * as a host and a path. */
static gboolean
address_read(
	AxisDefSourceFetch       *fetch,
	const AxisDefSourceStep  *step,
	const GPtrArray          *hosts,
	const gchar              *value,
	AxisDefSourceRequest     *request,
	gchar                   **elsewhere,
	gchar                   **problem
){
	g_autoptr(GUri) base = g_uri_parse(fetch->url != NULL ? fetch->url : "https://" NO_HOST "/", G_URI_FLAGS_ENCODED,
		NULL);
	g_autoptr(GUri) uri = NULL;
	g_autofree gchar *host = NULL;
	g_autofree gchar *with_port = NULL;
	const gchar *path;
	const gchar *query;

	if (value == NULL || value[0] == '\0' || strlen(value) > AXIS_HTTP_MAX_PATH_BYTES || base == NULL) {
		set_problem(problem, "its answer gave no address of the file");
		return FALSE;
	}
	uri = g_uri_parse_relative(base, value, G_URI_FLAGS_ENCODED | G_URI_FLAGS_PARSE_RELAXED, NULL);
	if (uri == NULL || g_uri_get_host(uri) == NULL || g_uri_get_userinfo(uri) != NULL) {
		set_problem(problem, "its answer gave an address of the file that cannot be used");
		return FALSE;
	}
	with_port = g_uri_get_port(uri) > 0 ? g_strdup_printf("%s:%d", g_uri_get_host(uri), g_uri_get_port(uri)) :
		g_strdup(g_uri_get_host(uri));
	host = axis_def_source_host_clean(with_port, NULL);
	if (host == NULL) {
		set_problem(problem, "its answer gave an address of the file that cannot be used");
		return FALSE;
	}
	if (g_strcmp0(g_uri_get_scheme(uri), "https") != 0) {
		set_problem(problem, "its answer gave an address of the file that is not https");
		return FALSE;
	}
	if (!step->any_host && !listed(hosts, host)) {
		if (problem != NULL && *problem == NULL)
			*problem = g_strdup_printf("it leads to %s, which is not one of the source's hosts", host);
		if (elsewhere != NULL)
			*elsewhere = g_steal_pointer(&host);
		return FALSE;
	}
	path = g_uri_get_path(uri);
	query = g_uri_get_query(uri);
	request->path = g_strconcat(path != NULL && path[0] != '\0' ? path : "/", query != NULL ? "?" : "",
		query != NULL ? query : "", NULL);
	if (!path_plain(request->path)) {
		set_problem(problem, "its answer gave an address of the file that cannot be used");
		return FALSE;
	}
	/* The key is for the source's hosts, also when an answer gives it back. */
	if (!listed(hosts, host) && (has_key(request->path, fetch->site.key) || host_has_key(host, fetch->site.key))) {
		set_problem(problem, "its answer gave an address elsewhere with the key in it, which Axis does not send there");
		return FALSE;
	}
	request->host = g_steal_pointer(&host);
	request->bare = step->any_host;
	return TRUE;
}

gboolean
axis_def_source_fetch_next(
	AxisDefSourceFetch    *fetch,
	AxisDefSourceRequest  *request,
	gchar                **elsewhere,
	gchar                **problem
){
	const AxisDefSource *source = fetch->site.source;
	const AxisDefSourceStep *step = fetch->next < source->steps->len ? g_ptr_array_index(source->steps, fetch->next) :
		NULL;
	g_autoptr(GPtrArray) hosts = axis_def_source_site_hosts(&fetch->site);

	memset(request, 0, sizeof(*request));
	if (problem != NULL)
		*problem = NULL;
	if (elsewhere != NULL)
		*elsewhere = NULL;
	if (step == NULL || hosts->len == 0) {
		set_problem(problem, step == NULL ? "it has no further step" : "its host is not set");
		return FALSE;
	}
	if (step->address != NULL) {
		g_autofree gchar *name = g_strconcat("Step.", step->address, NULL);

		if (!address_read(fetch, step, hosts, g_hash_table_lookup(fetch->vars, name), request, elsewhere, problem)) {
			axis_def_source_request_clear(request);
			return FALSE;
		}
	} else {
		g_autoptr(AxisDefSearch) reader = NULL;
		AxisHttpOrigin origin;
		AxisDefSite place;

		request->host = g_strdup(step->host != NULL ? step->host : g_ptr_array_index(hosts, 0));
		if (!open_site(&fetch->site, request->host, &origin, &place, problem)) {
			axis_def_source_request_clear(request);
			return FALSE;
		}
		reader = axis_def_reader_new(&place, fetch->vars, problem);
		request->path = reader != NULL ? axis_def_reader_path(reader, step->path, step->inputs, problem) : NULL;
		axis_http_origin_clear(&origin);
		if (request->path == NULL) {
			axis_def_source_request_clear(request);
			return FALSE;
		}
	}
	request->file = fetch->next + 1 == source->steps->len;
	request->redirect = step->redirect != NULL;
	if (fetch->url != NULL)
		memset(fetch->url, 0, strlen(fetch->url));
	g_free(fetch->url);
	fetch->url = g_strconcat("https://", request->host, request->path, NULL);
	fetch->next++;
	return TRUE;
}

gboolean
axis_def_source_fetch_redirected(
	AxisDefSourceFetch  *fetch,
	const gchar         *location,
	gchar              **problem
){
	const AxisDefSource *source = fetch->site.source;
	const AxisDefSourceStep *step = fetch->next > 0 && fetch->next < source->steps->len ?
		g_ptr_array_index(source->steps, fetch->next - 1) : NULL;

	if (problem != NULL)
		*problem = NULL;
	if (step == NULL || step->redirect == NULL) {
		set_problem(problem, "no redirect is expected of it");
		return FALSE;
	}
	if (location == NULL || location[0] == '\0' || strlen(location) > AXIS_HTTP_MAX_PATH_BYTES) {
		set_problem(problem, "its redirect does not say where it leads");
		return FALSE;
	}
	g_hash_table_replace(fetch->vars, g_strconcat("Step.", step->redirect, NULL), g_strdup(location));
	return TRUE;
}

/* What came where the definition expects a redirect. */
static AxisDefVerdict
no_redirect(
	const AxisDefSourceSite  *site,
	const gchar              *body,
	gsize                     length,
	AxisDefMeaning           *means,
	gchar                   **problem
){
	gsize looked = MIN(length, LOOK_BYTES);
	g_autofree gchar *start = g_utf8_make_valid(body != NULL ? body : "", body != NULL ? (gssize)looked : 0);

	if (axis_def_is_challenge(start)) {
		set_problem(problem, AXIS_DEF_CHALLENGE_PROBLEM);
		return AXIS_DEF_ANSWER_CHALLENGE;
	}
	*means = axis_def_source_meaning(site, 200, start);
	set_problem(problem, AXIS_DEF_DRIFT_PROBLEM ": it answered where its definition expects a redirect");
	return AXIS_DEF_ANSWER_DRIFT;
}

AxisDefVerdict
axis_def_source_fetch_read(
	AxisDefSourceFetch  *fetch,
	const gchar         *body,
	gsize                length,
	AxisDefMeaning      *means,
	gchar              **problem
){
	const AxisDefSource *source = fetch->site.source;
	const AxisDefSourceStep *step;
	g_autoptr(GPtrArray) blocks = NULL;
	g_autoptr(AxisDefSearch) reader = NULL;
	g_autoptr(GPtrArray) hosts = axis_def_source_site_hosts(&fetch->site);
	AxisHttpOrigin origin;
	AxisDefVerdict verdict;
	AxisDefSite place;
	gchar **values;
	guint quota_at;
	guint i;

	*means = AXIS_DEF_MEANS_NOTHING;
	if (problem != NULL)
		*problem = NULL;
	if (fetch->next == 0 || fetch->next >= source->steps->len || hosts->len == 0) {
		set_problem(problem, "there is no such answer to read");
		return AXIS_DEF_ANSWER_REFUSED;
	}
	step = g_ptr_array_index(source->steps, fetch->next - 1);
	if (step->redirect != NULL)
		return no_redirect(&fetch->site, body, length, means, problem);
	if (!open_site(&fetch->site, step->host != NULL ? step->host : g_ptr_array_index(hosts, 0), &origin, &place, problem))
		return AXIS_DEF_ANSWER_REFUSED;
	reader = axis_def_reader_new(&place, fetch->vars, problem);
	if (reader == NULL) {
		axis_http_origin_clear(&origin);
		return AXIS_DEF_ANSWER_REFUSED;
	}
	/* What the definition's answers look at, then the quota, then what the
	 * steps after it need (borrowed). */
	blocks = answer_blocks(source, g_ptr_array_new());
	quota_at = blocks->len;
	if (source->quota_left != NULL)
		g_ptr_array_add(blocks, source->quota_left);
	if (source->quota_day != NULL)
		g_ptr_array_add(blocks, source->quota_day);
	for (i = 0; i < step->reads->len; i++)
		g_ptr_array_add(blocks, g_ptr_array_index(step->reads, i));
	values = g_new0(gchar *, blocks->len + 1);
	verdict = axis_def_reader_values(reader, step->response, body, length, step->expect, blocks, values, problem);
	if (verdict == AXIS_DEF_ANSWER_READ) {
		guint at = quota_at;

		*means = means_of(source, 200, values);
		if (source->quota_left != NULL && values[at] != NULL) {
			gint64 left = axis_def_parse_count(values[at]);

			fetch->quota_left = left >= 0 && left <= 1000000 ? left : fetch->quota_left;
		}
		at += source->quota_left != NULL ? 1 : 0;
		if (source->quota_day != NULL && values[at] != NULL) {
			gint64 day = axis_def_parse_count(values[at]);

			fetch->quota_day = day >= 0 && day <= 1000000 ? day : fetch->quota_day;
		}
		at += source->quota_day != NULL ? 1 : 0;
		for (i = 0; *means == AXIS_DEF_MEANS_NOTHING && i < step->reads->len; i++) {
			const AxisDefBlock *block = g_ptr_array_index(step->reads, i);

			if (values[at + i] == NULL) {
				if (problem != NULL)
					*problem = g_strdup_printf("%s: its answer lacks %s", AXIS_DEF_DRIFT_PROBLEM, block->name);
				verdict = AXIS_DEF_ANSWER_DRIFT;
				break;
			}
			if (strlen(values[at + i]) <= AXIS_HTTP_MAX_PATH_BYTES)
				g_hash_table_replace(fetch->vars, g_strconcat("Step.", block->name, NULL), g_strdup(values[at + i]));
		}
	} else if (verdict == AXIS_DEF_ANSWER_DRIFT) {
		*means = body_means(&fetch->site, 200, step->response, body, length);
	}
	values_free(values, blocks->len);
	/* (The answers' blocks are this function's own; the others borrowed.) */
	for (i = 0; i < quota_at; i++)
		axis_def_block_free(g_ptr_array_index(blocks, i));
	axis_http_origin_clear(&origin);
	return verdict;
}

void
axis_def_source_fetch_quota(
	AxisDefSourceFetch *fetch,
	gint64             *left,
	gint64             *a_day
){
	*left = fetch->quota_left;
	*a_day = fetch->quota_day;
}
