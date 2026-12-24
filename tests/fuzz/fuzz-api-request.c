/*
 * fuzz-api-request.c - libFuzzer target for the strict reader of the API's
 * requests (api/axis-api-read.c)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The first byte chooses one of the operations below, whose parameters
 * have every type and place the reader takes; the rest, cut at its first
 * zero byte, is the raw query and then the body, read from buffers of
 * exactly their size.  Whatever they are:
 *
 *  - the input is read or refused, and a refusal says "invalid" or
 *    "unknown-member" with a sentence of Axis's own, never the input;
 *  - read twice, the same request gives the same outcome;
 *  - what is read keeps to each parameter's declaration: an integer
 *    within its bounds, an identifier from 1, a word from its list, text
 *    within its length and valid UTF-8 with no control character, an
 *    array within its count, and a required parameter is there.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "api/axis-api-read.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void
noop(AxisApiCall *call)
{
	(void)call;
}

static const gchar *const scope_words[] = { "movies", "shows", "all", NULL };
static const gchar *const outcome_words[] = { "trial", "replace", NULL };

static const AxisApiParam get_params[] = {
	{ "run_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "A run." },
	{ "after", AXIS_API_IN_QUERY, AXIS_API_TYPE_INTEGER, FALSE, 0, G_MAXINT32, NULL, 0, NULL, "After." },
	{ "limit", AXIS_API_IN_QUERY, AXIS_API_TYPE_INTEGER, FALSE, 1, 500, NULL, 0, NULL, "At most." },
	{ "archived", AXIS_API_IN_QUERY, AXIS_API_TYPE_BOOLEAN, FALSE, 0, 0, NULL, 0, NULL, "Archived too." },
	{ "q", AXIS_API_IN_QUERY, AXIS_API_TYPE_STRING, FALSE, 1, 200, NULL, 0, NULL, "Text." },
	{ NULL }
};

static const AxisApiParam post_params[] = {
	{ "run_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "A run." },
	{ "version", AXIS_API_IN_BODY, AXIS_API_TYPE_INTEGER, TRUE, 1, 1000000, NULL, 0, NULL, "A version." },
	{ "trial_ids", AXIS_API_IN_BODY, AXIS_API_TYPE_ARRAY, FALSE, 1, 100, NULL, AXIS_API_TYPE_ID, NULL, "Ids." },
	{ "units", AXIS_API_IN_BODY, AXIS_API_TYPE_ARRAY, FALSE, 1, 1000, NULL, AXIS_API_TYPE_INTEGER, NULL, "Units." },
	{ "scopes", AXIS_API_IN_BODY, AXIS_API_TYPE_ARRAY, FALSE, 1, 3, scope_words, AXIS_API_TYPE_WORD, NULL, "Words." },
	{ "outcome", AXIS_API_IN_BODY, AXIS_API_TYPE_WORD, FALSE, 0, 0, outcome_words, 0, NULL, "A word." },
	{ "confirm", AXIS_API_IN_BODY, AXIS_API_TYPE_BOOLEAN, FALSE, 0, 0, NULL, 0, NULL, "A yes." },
	{ "name", AXIS_API_IN_BODY, AXIS_API_TYPE_STRING, FALSE, 1, 64, NULL, 0, NULL, "A name." },
	{ NULL }
};

static const AxisApiParam document_params[] = {
	{ "definition", AXIS_API_IN_BODY, AXIS_API_TYPE_DOCUMENT, TRUE, 0, 0, NULL, 0, "docs/x.md", "A document." },
	{ "note", AXIS_API_IN_BODY, AXIS_API_TYPE_STRING, FALSE, 0, 200, NULL, 0, NULL, "A note." },
	{ NULL }
};

static const AxisApiOperation ops[] = {
	{ "fuzz_get", AXIS_API_GET, "/api/v1/runs/{run_id}", AXIS_API_SCOPE_READ, "Fuzz", "Read.", "Read.", "reads",
	  get_params, 200, NULL, NULL, "", "/api/v1/runs/1", "{}", "", noop },
	{ "fuzz_post", AXIS_API_POST, "/api/v1/runs/{run_id}/act", AXIS_API_SCOPE_ACT, "Fuzz", "Act.", "Act.", "acts",
	  post_params, 200, NULL, NULL, "{}", "/api/v1/runs/1/act", "{}", "", noop },
	{ "fuzz_document", AXIS_API_POST, "/api/v1/profiles/edit", AXIS_API_SCOPE_ACT, "Fuzz", "Edit.", "Edit.",
	  "acts", document_params, 200, NULL, NULL, "{}", "/api/v1/profiles/edit", "{}", "", noop },
	{ "fuzz_none", AXIS_API_POST, "/api/v1/work/resume", AXIS_API_SCOPE_ACT, "Fuzz", "Resume.", "Resume.", "acts",
	  NULL, 200, NULL, NULL, "{}", "/api/v1/work/resume", "{}", "", noop },
};

static gboolean
clean_text(const gchar *text)
{
	const gchar *p;

	if (!g_utf8_validate(text, -1, NULL))
		return FALSE;
	for (p = text; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (c < 0x20 || c == 0x7f)
			return FALSE;
	}
	return TRUE;
}

static void
check_input(
	const AxisApiOperation *op,
	const AxisApiInput     *input
){
	guint i;

	for (i = 0; op->params != NULL && op->params[i].name != NULL; i++) {
		const AxisApiParam *p = &op->params[i];
		gboolean has = axis_api_input_has(input, p->name);
		gint64 n = 0;
		gboolean b = FALSE;

		if (p->required && !has)
			abort();
		if (!has)
			continue;
		switch (p->type) {
		case AXIS_API_TYPE_ID:
			if (!axis_api_input_integer(input, p->name, &n) || n < 1 || n > (G_GINT64_CONSTANT(1) << 53) - 1)
				abort();
			break;
		case AXIS_API_TYPE_INTEGER:
			if (!axis_api_input_integer(input, p->name, &n) || n < p->min || n > p->max)
				abort();
			break;
		case AXIS_API_TYPE_BOOLEAN:
			if (!axis_api_input_boolean(input, p->name, &b))
				abort();
			break;
		case AXIS_API_TYPE_WORD: {
			const gchar *w = axis_api_input_text(input, p->name);

			if (w == NULL || !g_strv_contains(p->words, w))
				abort();
			break;
		}
		case AXIS_API_TYPE_STRING: {
			const gchar *t = axis_api_input_text(input, p->name);
			glong length;

			if (t == NULL || !clean_text(t))
				abort();
			length = g_utf8_strlen(t, -1);
			if (length < p->min || length > p->max)
				abort();
			break;
		}
		case AXIS_API_TYPE_ARRAY:
			if (p->item_type == AXIS_API_TYPE_WORD) {
				const gchar *const *words = axis_api_input_words(input, p->name);
				guint count;
				guint k;

				if (words == NULL)
					abort();
				count = g_strv_length((gchar **)words);
				if (count < (guint)p->min || count > (guint)p->max)
					abort();
				for (k = 0; k < count; k++)
					if (!g_strv_contains(p->words, words[k]))
						abort();
			} else {
				GArray *ids = axis_api_input_ids(input, p->name);
				guint k;

				if (ids == NULL || ids->len < (guint)p->min || ids->len > (guint)p->max)
					abort();
				for (k = 0; k < ids->len; k++) {
					gint64 v = g_array_index(ids, gint64, k);

					if (p->item_type == AXIS_API_TYPE_ID && v < 1)
						abort();
				}
			}
			break;
		default:
			break;
		}
	}
}

static gboolean
read_once(
	const AxisApiOperation *op,
	const gchar            *query,
	const gchar            *body,
	gsize                   body_length,
	gchar                 **error_word
){
	g_autoptr(GHashTable) values = g_hash_table_new(g_str_hash, g_str_equal);
	g_auto(AxisApiReadError) error = { 0 };
	g_autoptr(AxisApiInput) input = NULL;

	g_hash_table_insert(values, (gpointer)"run_id", (gpointer)"7");
	input = axis_api_read(op, values, query, body, body_length, &error);
	if (input != NULL) {
		if (error.error != NULL)
			abort();
		check_input(op, input);
		*error_word = NULL;
		return TRUE;
	}
	if (error.error == NULL || (strcmp(error.error, "invalid") != 0 && strcmp(error.error, "unknown-member") != 0) ||
	    error.message == NULL || error.message[0] == '\0')
		abort();
	*error_word = g_strdup(error.error);
	return FALSE;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	g_autofree gchar *query = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	const AxisApiOperation *op;
	const uint8_t *cut;
	gsize query_length;
	gsize body_length;

	if (size < 1)
		return 0;
	op = &ops[data[0] % G_N_ELEMENTS(ops)];
	data++;
	size--;
	cut = memchr(data, 0, size);
	query_length = cut != NULL ? (gsize)(cut - data) : 0;
	body_length = cut != NULL ? size - query_length - 1 : size;
	query = g_strndup((const gchar *)data, query_length);
	/* The body in a buffer of its size alone, as a request's bytes are. */
	body = g_malloc(body_length > 0 ? body_length : 1);
	memcpy(body, cut != NULL ? cut + 1 : data, body_length);
	if (read_once(op, cut != NULL ? query : NULL, body, body_length, &first) !=
	    read_once(op, cut != NULL ? query : NULL, body, body_length, &second) || g_strcmp0(first, second) != 0)
		abort();
	return 0;
}
