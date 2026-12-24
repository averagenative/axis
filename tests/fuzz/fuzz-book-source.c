/*
 * fuzz-book-source.c - libFuzzer target for the definition of a direct
 * source of books (indexer/def/axis-def-source.h): reading and judging it,
 * the requests it builds, and what it reads of an answer
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is a definition, then a line "%%%%", then an answer (of the
 * search, and of each fetch step; a step that expects a redirect is given what
 * follows "Location: " in it, when it has that).  Whatever it is, the code
 * returns without crashing or allocating without bound, and:
 *
 *  - a definition is read or refused with a reason, never both, and is
 *    usable exactly when it names no need;
 *  - the hosts that are told a contact address are of its own list, each once;
 *  - its limits, hosts and steps are within their bounds, a last step reads
 *    nothing, and a redirect is expected of the step before it alone, which
 *    reads nothing either and whose address the last step asks;
 *  - every request is for a host the source may reach, except the file's
 *    own address when the definition says so, and is a plain path;
 *  - a result has a title, something that tells its file from another at
 *    every search, no more fields than a search may have, and checksums, a
 *    year and an ISBN of their forms;
 *  - a search of a usable definition ends in good time;
 *  - no problem said holds the source's key once the module has blanked it
 *    out as it does before anything is kept or logged
 *    (axis_books_source_key_blanked()), in any case of letters, nor does a
 *    result, nor a request to a host that is not the source's: the answer
 *    may give the key back (as a host, in a title), and only a definition
 *    that writes the key out itself is passed by;
 *  - what the module takes of a result (axis_books_source_take_result()) is
 *    what the table of a source's releases takes: a name of 1 to 300
 *    characters without a control character, a title of 1 to 300, authors
 *    of 1 to 300, a language of 1 to 40, a format of the ebook formats, and
 *    checksums and an ISBN of their forms.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/axis-http-blank.h"
#include "indexer/def/axis-def-source.h"
#include "modules/books/axis-books-source-take.h"

#define KEY "k3y-of-a-member-77"
#define SEPARATOR "%%%%"
#define LOCATION "Location: "
#define NOW_US (G_GINT64_CONSTANT(1790000000) * G_USEC_PER_SEC)

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void
fail(int line)
{
	fprintf(stderr, "fuzz-book-source: the check at line %d failed\n", line);
	abort();
}

/* What the engine said, as the module keeps it: with the key blanked out. */
static void
check_said(const gchar *problem)
{
	g_autofree gchar *kept = NULL;

	if (problem == NULL)
		return;
	if (!g_utf8_validate(problem, -1, NULL))
		fail(__LINE__);
	kept = axis_books_source_key_blanked(g_strdup(problem), KEY);
	if (axis_http_holds_secret(kept, KEY, TRUE))
		fail(__LINE__);
}

/* A column of the table of a source's releases: NULL, or 1 to @most
 * characters of UTF-8 (without a control character with @plain). */
static gboolean
column_ok(
	const gchar *text,
	glong        most,
	gboolean     plain
){
	const gchar *p;

	if (text == NULL)
		return TRUE;
	if (!g_utf8_validate(text, -1, NULL) || text[0] == '\0' || g_utf8_strlen(text, -1) > most)
		return FALSE;
	for (p = text; plain && *p != '\0'; p++) {
		if (((guchar)*p >= 0x01 && (guchar)*p <= 0x1f) || *p == 0x7f)
			return FALSE;
	}
	return TRUE;
}

static void
check_path(const gchar *path)
{
	const gchar *p;

	if (path == NULL || path[0] != '/' || path[1] == '/' || strlen(path) > AXIS_HTTP_MAX_PATH_BYTES)
		fail(__LINE__);
	for (p = path; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f || *p == '#' || *p == '\\')
			fail(__LINE__);
	}
}

static gboolean
hex(
	const gchar *text,
	gsize        digits
){
	return text == NULL || (strlen(text) == digits && strspn(text, "0123456789abcdef") == digits);
}

static void
check_source(const AxisDefSource *source)
{
	g_autofree gchar *problem = axis_def_problem(source->def);
	guint i;

	if (axis_def_usable(source->def) != (problem == NULL))
		fail(__LINE__);
	check_said(problem);
	if (source->hosts->len > AXIS_DEF_SOURCE_MAX_HOSTS || source->steps->len > AXIS_DEF_SOURCE_MAX_STEPS ||
	    source->answers->len > AXIS_DEF_SOURCE_MAX_ANSWERS)
		fail(__LINE__);
	if (source->searches_minute < 1 || source->searches_minute > AXIS_DEF_SOURCE_MAX_MINUTE ||
	    source->fetches_minute < 1 || source->fetches_minute > AXIS_DEF_SOURCE_MAX_MINUTE ||
	    source->searches_day < 1 || source->searches_day > AXIS_DEF_SOURCE_MAX_DAY ||
	    source->fetches_day < 1 || source->fetches_day > AXIS_DEF_SOURCE_MAX_DAY ||
	    source->wait_s > AXIS_DEF_SOURCE_MAX_WAIT_S)
		fail(__LINE__);
	for (i = 0; i < source->hosts->len; i++) {
		g_autofree gchar *again = axis_def_source_host_clean(g_ptr_array_index(source->hosts, i), NULL);

		if (g_strcmp0(again, g_ptr_array_index(source->hosts, i)) != 0)
			fail(__LINE__);
	}
	if (!axis_def_source_same_hosts(source, source))
		fail(__LINE__);
	if (source->contacts->len > source->hosts->len || (source->contacts->len > 0) !=
	    axis_def_source_tells_contact(source, NULL))
		fail(__LINE__);
	for (i = 0; i < source->contacts->len; i++) {
		const gchar *host = g_ptr_array_index(source->contacts, i);
		guint k;
		guint n = 0;

		for (k = 0; k < source->hosts->len; k++)
			n += strcmp(g_ptr_array_index(source->hosts, k), host) == 0 ? 1 : 0;
		if (n == 0 || !axis_def_source_tells_contact(source, host))
			fail(__LINE__);
		for (k = 0; k < i; k++) {
			if (strcmp(g_ptr_array_index(source->contacts, k), host) == 0)
				fail(__LINE__);
		}
	}
	if (!axis_def_usable(source->def))
		return;
	if (source->wait_s > axis_def_source_longest_wait(source) || (source->def->paths->len > 1 &&
	    (source->def->paths->len - 1) * source->wait_s > AXIS_DEF_SOURCE_MAX_SLEEP_S))
		fail(__LINE__);
	if (!source->takes_md5 && axis_def_field(source->def, "id") == NULL && axis_def_field(source->def, "md5") == NULL &&
	    axis_def_field(source->def, "sha1") == NULL && axis_def_field(source->def, "sha256") == NULL)
		fail(__LINE__);
	if (source->steps->len == 0 || (source->host_setting ? source->hosts->len != 0 : source->hosts->len == 0))
		fail(__LINE__);
	for (i = 0; i < source->steps->len; i++) {
		const AxisDefSourceStep *step = g_ptr_array_index(source->steps, i);
		gboolean last = i + 1 == source->steps->len;

		if ((last && step->reads->len > 0) || (step->any_host && !last) || (step->path == NULL) == (step->address == NULL))
			fail(__LINE__);
		if (!last && (step->expect == NULL) != (step->redirect != NULL))
			fail(__LINE__);
		if (step->redirect != NULL) {
			const AxisDefSourceStep *next = i + 2 == source->steps->len ? g_ptr_array_index(source->steps, i + 1) : NULL;

			if (next == NULL || g_strcmp0(next->address, step->redirect) != 0 || step->reads->len > 0)
				fail(__LINE__);
		}
	}
}

static void
check_host(
	const AxisDefSourceSite    *site,
	const AxisDefSourceRequest *request
){
	g_autoptr(GPtrArray) hosts = axis_def_source_site_hosts(site);
	guint i;

	if ((request->bare && !request->file) || (request->redirect && request->file))
		fail(__LINE__);
	for (i = 0; i < hosts->len; i++) {
		if (strcmp(g_ptr_array_index(hosts, i), request->host) == 0)
			return;
	}
	/* (Of the source's own hosts, one may be asked with its key.) */
	if (!request->bare || axis_http_holds_secret(request->path, KEY, TRUE) ||
	    axis_http_holds_secret(request->host, KEY, TRUE))
		fail(__LINE__);
}

/* What a result says is stored and shown. */
static void
check_fields(const AxisDefSourceResult *result)
{
	GHashTableIter iter;
	gpointer value;

	/* (Its MD5 is always there, for a source that takes one.) */
	if (g_hash_table_size(result->fields) > AXIS_DEF_SOURCE_MAX_FIELDS + 1)
		fail(__LINE__);
	if (result->id == NULL && result->md5 == NULL && result->sha1 == NULL && result->sha256 == NULL)
		fail(__LINE__);
	if (result->id != NULL && (result->id[0] == '\0' || strlen(result->id) > AXIS_DEF_SOURCE_MAX_VALUE))
		fail(__LINE__);
	g_hash_table_iter_init(&iter, result->fields);
	while (g_hash_table_iter_next(&iter, NULL, &value)) {
		if (strlen(value) > AXIS_DEF_SOURCE_MAX_VALUE || axis_http_holds_secret(value, KEY, TRUE))
			fail(__LINE__);
	}
	if (axis_http_holds_secret(result->title, KEY, TRUE) || axis_http_holds_secret(result->authors, KEY, TRUE) ||
	    axis_http_holds_secret(result->language, KEY, TRUE) || axis_http_holds_secret(result->id, KEY, TRUE))
		fail(__LINE__);
}

/* What the module stores of @result once it took it
 * (axis_books_source_take_result()), with its @name, as the table of a
 * source's releases takes it. */
static void
check_taken(
	const AxisDefSourceResult *result,
	const gchar               *name
){
	static const gchar *const formats[] = { "epub", "kepub", "azw3", "azw", "mobi", "pdf", NULL };
	const gchar *p;

	if (!column_ok(name, 300, TRUE) || name == NULL || !column_ok(result->title, 300, FALSE) ||
	    result->title == NULL || !column_ok(result->authors, 300, FALSE) || !column_ok(result->language, 40, FALSE))
		fail(__LINE__);
	if (result->format != NULL && !g_strv_contains(formats, result->format))
		fail(__LINE__);
	if (result->isbn != NULL) {
		if (strlen(result->isbn) != 13 || (strncmp(result->isbn, "978", 3) != 0 && strncmp(result->isbn, "979", 3) != 0))
			fail(__LINE__);
		for (p = result->isbn; *p != '\0'; p++) {
			if (!g_ascii_isdigit(*p))
				fail(__LINE__);
		}
	}
}

static void
run_fetch(
	const AxisDefSourceSite *site,
	GHashTable              *fields,
	const gchar             *body,
	gsize                    length
){
	g_autofree gchar *problem = NULL;
	g_autoptr(AxisDefSourceFetch) fetch = axis_def_source_fetch_new(site, fields, &problem);
	guint steps = 0;

	const gchar *at = length > 0 ? g_strstr_len(body, (gssize)length, LOCATION) : NULL;
	g_autofree gchar *location = at != NULL ? g_strndup(at + strlen(LOCATION), length - (gsize)(at - body) -
		strlen(LOCATION)) : NULL;

	if (location != NULL)
		location[strcspn(location, "\r\n")] = '\0';
	check_said(problem);
	while (fetch != NULL) {
		AxisDefSourceRequest request;
		g_autofree gchar *elsewhere = NULL;
		g_autofree gchar *why = NULL;
		AxisDefMeaning means;
		AxisDefVerdict verdict;
		gboolean file;
		gboolean redirect;
		gint64 left;
		gint64 day;

		if (!axis_def_source_fetch_next(fetch, &request, &elsewhere, &why)) {
			if (why == NULL)
				fail(__LINE__);
			check_said(why);
			return;
		}
		if (++steps > AXIS_DEF_SOURCE_MAX_STEPS)
			fail(__LINE__);
		check_path(request.path);
		check_host(site, &request);
		file = request.file;
		redirect = request.redirect;
		axis_def_source_request_clear(&request);
		if (file)
			return;
		if (axis_def_source_fetch_redirected(fetch, location, &why)) {
			if (!redirect || location == NULL)
				fail(__LINE__);
			continue;
		}
		if (why == NULL)
			fail(__LINE__);
		g_clear_pointer(&why, g_free);
		verdict = axis_def_source_fetch_read(fetch, body, length, &means, &why);
		check_said(why);
		axis_def_source_fetch_quota(fetch, &left, &day);
		if (left < -1 || left > 1000000 || day < -1 || day > 1000000)
			fail(__LINE__);
		if (verdict != AXIS_DEF_ANSWER_READ && why == NULL)
			fail(__LINE__);
		/* (What came in place of a redirect is never read.) */
		if (redirect && verdict == AXIS_DEF_ANSWER_READ)
			fail(__LINE__);
		if (verdict != AXIS_DEF_ANSWER_READ || means != AXIS_DEF_MEANS_NOTHING)
			return;
	}
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const gchar *text = (const gchar *)data;
	const gchar *at = size > 0 ? g_strstr_len(text, (gssize)size, "\n" SEPARATOR "\n") : NULL;
	gsize def_length = at != NULL ? (gsize)(at - text) + 1 : size;
	const gchar *body = at != NULL ? at + strlen(SEPARATOR) + 2 : "";
	gsize length = at != NULL ? size - (gsize)(body - text) : 0;
	g_autofree gchar *problem = NULL;
	g_autoptr(AxisDefSource) source = NULL;
	g_autoptr(GPtrArray) results = NULL;
	AxisDefSourceSite site;
	guint i;

	if (size > AXIS_DEF_MAX_BYTES + 16)
		return 0;
	/* (A definition that writes the key out itself may see it said back; an
	 * answer that gives it back is the source's doing, and is judged.) */
	{
		g_autofree gchar *own = g_ascii_strdown(text, (gssize)def_length);

		if (strstr(own, KEY) != NULL)
			return 0;
	}
	source = axis_def_source_load(text, def_length, &problem);
	if ((source == NULL) != (problem != NULL))
		fail(__LINE__);
	check_said(problem);
	if (source == NULL)
		return 0;
	check_source(source);
	if (!axis_def_usable(source->def))
		return 0;
	memset(&site, 0, sizeof(site));
	site.source = source;
	site.host = "mirror.example.org";
	site.key = KEY;
	site.now_us = NOW_US;
	{
		g_autofree gchar *start = g_utf8_make_valid(body, (gssize)MIN(length, 512));

		(void)axis_def_source_meaning(&site, 403, start);
		(void)axis_def_source_meaning(&site, 429, NULL);
	}
	results = g_ptr_array_new_with_free_func((GDestroyNotify)axis_def_source_result_free);
	if (!source->takes_md5) {
		g_autofree gchar *why = NULL;
		g_autoptr(AxisDefSourceSearch) search = axis_def_source_search_new(&site, "The Saltmere Ledger", "Ann Example",
			"9780000000026", &why);

		check_said(why);
		for (i = 0; search != NULL && i < axis_def_source_search_n_requests(search); i++) {
			g_autofree gchar *said = NULL;
			AxisDefMeaning means;
			guint before = results->len;

			check_path(axis_def_source_search_path(search, i));
			if (axis_def_source_search_read(search, i, body, length, results, &means, &said) != AXIS_DEF_ANSWER_READ &&
			    (said == NULL || results->len != before))
				fail(__LINE__);
			check_said(said);
		}
	}
	if (results->len > AXIS_DEF_SOURCE_MAX_RESULTS)
		fail(__LINE__);
	for (i = 0; i < results->len; i++) {
		const AxisDefSourceResult *result = g_ptr_array_index(results, i);
		g_autofree gchar *name = axis_def_source_result_name(result, "publicshelf 1a2b3c4d");

		if (result->title == NULL || result->title[0] == '\0' || !hex(result->md5, 32) || !hex(result->sha1, 40) ||
		    !hex(result->sha256, 64) || (result->isbn != NULL && strlen(result->isbn) != 13) || result->year < 0 ||
		    result->year > 2200)
			fail(__LINE__);
		check_fields(result);
		if (!g_utf8_validate(name, -1, NULL) || g_utf8_strlen(name, -1) > AXIS_INDEXER_NAME_MAX_CHARS ||
		    axis_http_holds_secret(name, KEY, TRUE))
			fail(__LINE__);
	}
	if (results->len > 0) {
		run_fetch(&site, ((const AxisDefSourceResult *)g_ptr_array_index(results, 0))->fields, body, length);
		/* (Then what the module takes of each, as it is stored: it may change
		 * a result's format and language.) */
		for (i = 0; i < results->len; i++) {
			AxisDefSourceResult *result = g_ptr_array_index(results, i);
			g_autofree gchar *name = NULL;

			if (!axis_books_source_take_result(result))
				continue;
			name = axis_def_source_result_name(result, "publicshelf 1a2b3c4d");
			check_taken(result, name);
		}
	} else {
		g_autoptr(GHashTable) fields = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

		g_hash_table_insert(fields, g_strdup("md5"), g_strdup("0123456789abcdef0123456789abcdef"));
		g_hash_table_insert(fields, g_strdup("ref"), g_strdup("a b/../c?d#e"));
		run_fetch(&site, fields, body, length);
	}
	return 0;
}
