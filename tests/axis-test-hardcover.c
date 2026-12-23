/*
 * axis-test-hardcover.c - a stand-in Hardcover for the tests
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-hardcover.h"

#include <string.h>

#include "axis-test-meta-fixture.h"
#include "meta/axis-meta-hardcover.h"

#define DIR "tests/fixtures/hardcover/"

static GBytes *
fixture(const gchar *name)
{
	g_autofree gchar *path = g_strconcat(DIR, name, NULL);
	g_autoptr(GError) error = NULL;
	gchar *text = NULL;
	gsize length = 0;

	if (!g_file_get_contents(path, &text, &length, &error))
		g_error("cannot read %s: %s", path, error->message);
	return g_bytes_new_take(text, length);
}

static void
answer_json(
	AxisTestPlexAnswer *answer,
	guint               status,
	GBytes             *body
){
	answer->status = status;
	answer->content_type = g_strdup("application/json");
	answer->body = body;
}

static void
answer_file(
	AxisTestPlexAnswer *answer,
	guint               status,
	const gchar        *name
){
	answer_json(answer, status, fixture(name));
}

/* A full page (100) of made-up works of Bea Sample's: the works
 * 9200000 + 100 * @page onwards. */
static GBytes *
full_page(guint page)
{
	GString *text = g_string_new("{\"data\": {\"contributions\": [");
	guint i;

	for (i = 0; i < 100; i++) {
		guint id = 9200000 + page * 100 + i;

		g_string_append_printf(text, "%s{\"contribution\": null, \"book\": {\"id\": %u, \"title\": \"Made-up "
			"Sample Work %u\", \"subtitle\": null, \"release_date\": \"2019-01-01\", \"release_year\": 2019, "
			"\"compilation\": false, \"is_partial_book\": false, \"canonical_id\": null, \"image\": null, "
			"\"contributions\": [{\"contribution\": null, \"author\": {\"id\": 8100002, \"name\": \"Bea Sample\"}}], "
			"\"editions\": []}}", i > 0 ? ", " : "", id, id);
	}
	g_string_append(text, "]}}");
	return g_string_free_to_bytes(text);
}

gchar *
axis_test_hardcover_fixture_text(
	const gchar *name,
	...
){
	g_autoptr(GBytes) bytes = fixture(name);
	gsize length = 0;
	const gchar *data = g_bytes_get_data(bytes, &length);
	gchar *text = g_strndup(data, length);
	const gchar *from;
	va_list args;

	va_start(args, name);
	while ((from = va_arg(args, const gchar *)) != NULL) {
		const gchar *to = va_arg(args, const gchar *);
		g_auto(GStrv) parts = g_strsplit(text, from, -1);

		if (g_strv_length(parts) < 2)
			g_error("%s holds no %s", name, from);
		g_free(text);
		text = g_strjoinv(to, parts);
	}
	va_end(args);
	return text;
}

void
axis_test_hardcover_set_body(
	AxisTestHardcover *self,
	gboolean           author,
	const gchar       *body
){
	g_mutex_lock(&self->lock);
	if (author) {
		g_free(self->author_body);
		self->author_body = g_strdup(body);
	} else {
		g_free(self->series_body);
		self->series_body = g_strdup(body);
	}
	g_mutex_unlock(&self->lock);
}

void
axis_test_hardcover_set_answer(
	AxisTestHardcover *self,
	gboolean           books,
	const gchar       *body
){
	g_mutex_lock(&self->lock);
	if (books) {
		g_free(self->books_body);
		self->books_body = g_strdup(body);
	} else {
		g_free(self->work_body);
		self->work_body = g_strdup(body);
	}
	g_mutex_unlock(&self->lock);
}

void
axis_test_hardcover_set_search(
	AxisTestHardcover *self,
	const gchar       *words,
	const gchar       *body
){
	g_mutex_lock(&self->lock);
	if (self->searches == NULL)
		self->searches = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	g_hash_table_insert(self->searches, g_strdup(words), g_strdup(body));
	g_mutex_unlock(&self->lock);
}

gchar *
axis_test_hardcover_take_asked(AxisTestHardcover *self)
{
	gchar *asked;

	g_mutex_lock(&self->lock);
	asked = g_strdup(self->asked->str);
	g_string_truncate(self->asked, 0);
	g_mutex_unlock(&self->lock);
	return asked;
}

void
axis_test_hardcover_set_signin_in_errors(
	AxisTestHardcover *self,
	gboolean           in_errors
){
	g_mutex_lock(&self->lock);
	self->signin_in_errors = in_errors;
	g_mutex_unlock(&self->lock);
}

/* With the lock held: the headers of every answer, when asked for. */
static void
add_headers(
	AxisTestHardcover  *self,
	AxisTestPlexAnswer *answer,
	gboolean            busy
){
	GPtrArray *headers = g_ptr_array_new();

	if (self->ratelimit) {
		g_ptr_array_add(headers, g_strdup("RateLimit-Policy"));
		g_ptr_array_add(headers, g_strdup("\"Free\";q=60;w=60;burst=10, \"daily\";q=5000;w=86400"));
		g_ptr_array_add(headers, g_strdup("RateLimit"));
		g_ptr_array_add(headers, g_strdup_printf("\"Free\";r=8;t=0, \"daily\";r=%" G_GINT64_FORMAT ";t=51234",
			self->day_remaining));
	}
	if (busy) {
		g_ptr_array_add(headers, g_strdup("Retry-After"));
		g_ptr_array_add(headers, g_strdup("1"));
	}
	if (headers->len == 0) {
		g_ptr_array_free(headers, TRUE);
		return;
	}
	g_ptr_array_add(headers, NULL);
	answer->headers = (gchar **)g_ptr_array_free(headers, FALSE);
}

static gboolean
form_of(
	const AxisTestPlexRequest *request,
	GHashTable               **form
){
	gsize length = 0;
	const gchar *body = request->body != NULL ? g_bytes_get_data(request->body, &length) : NULL;

	*form = body != NULL ? g_uri_parse_params(body, (gssize)length, "&", G_URI_PARAMS_WWW_FORM, NULL) : NULL;
	return *form != NULL;
}

/* With the lock held: a new pair of tokens. */
static GBytes *
new_tokens(AxisTestHardcover *self)
{
	gchar *text;

	self->serial++;
	g_free(self->access);
	g_free(self->refresh);
	self->access = g_strdup_printf("hc_at_made_up_%04u", self->serial);
	self->refresh = g_strdup_printf("hc_rt_made_up_%04u", self->serial);
	g_ptr_array_add(self->given, g_strdup(self->access));
	g_ptr_array_add(self->given, g_strdup(self->refresh));
	text = g_strdup_printf("{\"access_token\": \"%s\", \"refresh_token\": \"%s\", \"token_type\": \"Bearer\","
		" \"expires_in\": 604800, \"scope\": \"read:catalog\"}", self->access, self->refresh);
	return g_bytes_new_take(text, strlen(text));
}

static gboolean
spent(
	AxisTestHardcover *self,
	const gchar       *token
){
	guint i;

	for (i = 0; i < self->spent->len; i++) {
		if (g_strcmp0(g_ptr_array_index(self->spent, i), token) == 0)
			return TRUE;
	}
	return FALSE;
}

/* With the lock held. */
static void
handle_token(
	AxisTestHardcover   *self,
	GHashTable          *form,
	AxisTestPlexAnswer  *answer
){
	const gchar *grant = g_hash_table_lookup(form, "grant_type");

	if (g_strcmp0(g_hash_table_lookup(form, "client_id"), AXIS_BOOKS_HARDCOVER_CLIENT_ID) != 0) {
		answer_json(answer, 401, g_bytes_new_static("{\"error\": \"invalid_client\"}", 27));
		return;
	}
	if (g_strcmp0(grant, "urn:ietf:params:oauth:grant-type:device_code") == 0) {
		self->polls++;
		if (g_strcmp0(g_hash_table_lookup(form, "device_code"), AXIS_TEST_HARDCOVER_DEVICE_CODE) != 0 ||
		    self->device_used)
			answer_file(answer, 400, "invalid-grant.json");
		else if (self->slow_down) {
			self->slow_down = FALSE;
			answer_file(answer, 400, "slow-down.json");
		} else if (self->denied)
			answer_file(answer, 400, "denied.json");
		else if (!self->approved)
			answer_file(answer, 400, "pending.json");
		else {
			self->device_used = TRUE;
			answer_json(answer, 200, new_tokens(self));
		}
		return;
	}
	if (g_strcmp0(grant, "refresh_token") == 0) {
		const gchar *token = g_hash_table_lookup(form, "refresh_token");

		self->renewals++;
		if (g_hash_table_lookup(form, "scope") != NULL)
			g_error("a renewal sent a scope");
		if (token != NULL && spent(self, token)) {
			/* Sent twice: the whole chain is revoked. */
			self->chain_revoked = TRUE;
			g_clear_pointer(&self->access, g_free);
			g_clear_pointer(&self->refresh, g_free);
			answer_file(answer, 400, "invalid-grant.json");
			return;
		}
		switch (self->renew_mode) {
		case AXIS_TEST_HARDCOVER_BUSY:
			answer_json(answer, 429, g_bytes_new_static("{}", 2));
			add_headers(self, answer, TRUE);
			return;
		case AXIS_TEST_HARDCOVER_REFUSE:
			if (token != NULL)
				g_ptr_array_add(self->spent, g_strdup(token));
			g_clear_pointer(&self->access, g_free);
			g_clear_pointer(&self->refresh, g_free);
			answer_file(answer, 400, "invalid-grant.json");
			return;
		case AXIS_TEST_HARDCOVER_DROP:
		case AXIS_TEST_HARDCOVER_BROKEN:
			/* Taken in, and rotated: the answer is lost. */
			if (token != NULL && g_strcmp0(token, self->refresh) == 0) {
				g_ptr_array_add(self->spent, g_strdup(token));
				g_bytes_unref(new_tokens(self));
			}
			if (self->renew_mode == AXIS_TEST_HARDCOVER_DROP) {
				answer->hang = TRUE;
				answer->status = 200;
			} else {
				answer_json(answer, 500, g_bytes_new_static("{}", 2));
			}
			return;
		default:
			break;
		}
		if (token == NULL || g_strcmp0(token, self->refresh) != 0) {
			answer_file(answer, 400, "invalid-grant.json");
			return;
		}
		g_ptr_array_add(self->spent, g_strdup(token));
		answer_json(answer, 200, new_tokens(self));
		add_headers(self, answer, FALSE);
		return;
	}
	answer_json(answer, 400, g_bytes_new_static("{\"error\": \"unsupported_grant_type\"}", 35));
}

/* The value of "name":N or "name":"text" in a GraphQL request's body. */
static gchar *
variable(
	const gchar *body,
	const gchar *name
){
	g_autofree gchar *key = g_strdup_printf("\"%s\":", name);
	const gchar *at = strstr(body, key);
	const gchar *end;

	if (at == NULL)
		return NULL;
	at += strlen(key);
	if (*at == '"') {
		at++;
		end = strchr(at, '"');
	} else {
		end = at + strspn(at, "0123456789");
	}
	return end != NULL ? g_strndup(at, (gsize)(end - at)) : NULL;
}

/* With the lock held. */
static void
handle_query(
	AxisTestHardcover          *self,
	const AxisTestPlexRequest  *request,
	AxisTestPlexAnswer         *answer
){
	const gchar *auth = axis_test_plex_request_header(request, "Authorization");
	gsize length = 0;
	const gchar *data = request->body != NULL ? g_bytes_get_data(request->body, &length) : NULL;
	g_autofree gchar *body = data != NULL ? g_strndup(data, length) : g_strdup("");
	g_autofree gchar *id = NULL;
	g_autofree gchar *name = NULL;

	if (auth == NULL || !g_str_has_prefix(auth, "Bearer ") || self->access == NULL ||
	    strcmp(auth + 7, self->access) != 0 || self->query_mode == AXIS_TEST_HARDCOVER_REFUSE) {
		self->refused_queries++;
		if (self->signin_in_errors)
			answer_file(answer, 200, "graphql-invalid-jwt.json");
		else
			answer_file(answer, 401, "invalid-token.json");
		return;
	}
	if (strstr(body, "mutation") != NULL)
		g_error("a query to Hardcover holds a mutation");
	self->queries++;
	if (self->ratelimit && self->day_remaining > 0)
		self->day_remaining--;
	switch (self->query_mode) {
	case AXIS_TEST_HARDCOVER_BUSY:
		answer_json(answer, 429, g_bytes_new_static("{}", 2));
		add_headers(self, answer, TRUE);
		return;
	case AXIS_TEST_HARDCOVER_CAPACITY:
		answer_file(answer, 403, "capacity.json");
		add_headers(self, answer, FALSE);
		return;
	case AXIS_TEST_HARDCOVER_BROKEN:
		answer_json(answer, 500, g_bytes_new_static("{}", 2));
		return;
	case AXIS_TEST_HARDCOVER_QUESTION_OLD:
		answer_file(answer, 200, "errors.json");
		add_headers(self, answer, FALSE);
		return;
	case AXIS_TEST_HARDCOVER_GRAPHQL_BUSY:
		answer_file(answer, 200, "graphql-busy.json");
		add_headers(self, answer, FALSE);
		return;
	default:
		break;
	}
	if (strstr(body, "book_series(where") != NULL) {
		id = variable(body, "id");
		if (g_strcmp0(id, "7100001") == 0 && self->series_body != NULL)
			answer_json(answer, 200, g_bytes_new(self->series_body, strlen(self->series_body)));
		else if (g_strcmp0(id, "7100001") == 0)
			name = g_strdup(self->later ? "series-7100001-later.json" : "series-7100001.json");
		else
			answer_json(answer, 200, g_bytes_new_static("{\"data\": {\"book_series\": []}}", 29));
	} else if (strstr(body, "contributions(where") != NULL) {
		g_autofree gchar *offset = variable(body, "offset");

		id = variable(body, "id");
		if (g_strcmp0(id, "8100001") == 0 && g_strcmp0(offset, "0") == 0 && self->author_body != NULL)
			answer_json(answer, 200, g_bytes_new(self->author_body, strlen(self->author_body)));
		else if (g_strcmp0(id, "8100001") == 0 && g_strcmp0(offset, "0") == 0)
			name = g_strdup(self->later ? "author-8100001-later.json" : "author-8100001.json");
		else if (g_strcmp0(id, "8100002") == 0 && offset != NULL &&
		         g_ascii_strtoull(offset, NULL, 10) / 100 < self->author_pages)
			answer_json(answer, 200, full_page(self->author_repeat ? 0 : (guint)(g_ascii_strtoull(offset, NULL, 10) /
				100)));
		else
			answer_json(answer, 200, g_bytes_new_static("{\"data\": {\"contributions\": []}}", 31));
	} else if (strstr(body, "books_by_pk") != NULL) {
		id = variable(body, "id");
		if (g_strcmp0(id, AXIS_TEST_HARDCOVER_GATE) == 0 && self->work_body != NULL)
			answer_json(answer, 200, g_bytes_new(self->work_body, strlen(self->work_body)));
		else if (self->query_mode == AXIS_TEST_HARDCOVER_OTHER_SHAPE && g_strcmp0(id, AXIS_TEST_HARDCOVER_GATE) == 0)
			name = g_strdup("work-other-shape.json");
		else if (g_strcmp0(id, "9100001") == 0 || g_strcmp0(id, "9100003") == 0 || g_strcmp0(id, "9100004") == 0)
			name = g_strdup_printf("work-%s.json", id);
		else
			name = g_strdup("work-missing.json");
	} else if (strstr(body, "search(") != NULL) {
		g_autofree gchar *q = variable(body, "q");
		g_autofree gchar *page = variable(body, "page");
		gboolean authors = strstr(body, "author_names") != NULL;
		gboolean gus = q != NULL && strstr(q, "gus") != NULL;

		if (!authors) {
			g_free(self->searched);
			self->searched = g_strdup(q);
			g_string_append_printf(self->asked, "%s%s", self->asked->len > 0 ? "; " : "", q != NULL ? q : "");
		}
		if (self->searches != NULL)
			name = g_strdup(q != NULL && g_hash_table_contains(self->searches, q) ? "search.json" :
				"search-empty.json");
		else if (gus && (g_strcmp0(page, "1") == 0 || g_strcmp0(page, "2") == 0))
			name = g_strdup_printf("%s-gus-%s.json", authors ? "author" : "search", page);
		else if (authors || gus || (q != NULL && strstr(q, "nothing") != NULL))
			name = g_strdup("search-empty.json");
		else
			name = g_strdup("search.json");
	} else if (strstr(body, "books(where") != NULL) {
		const gchar *found = self->searches != NULL && self->searched != NULL ?
			g_hash_table_lookup(self->searches, self->searched) : NULL;

		if (found != NULL)
			answer_json(answer, 200, g_bytes_new(found, strlen(found)));
		else if (self->books_body != NULL && strstr(body, "91003") == NULL)
			answer_json(answer, 200, g_bytes_new(self->books_body, strlen(self->books_body)));
		else
			name = g_strdup(strstr(body, "91003") != NULL ? "books-gus.json" :
				self->query_mode == AXIS_TEST_HARDCOVER_BOOK_OTHER_SHAPE ? "books-other-shape.json" : "books.json");
	} else if (strstr(body, "editions(where") != NULL) {
		g_autofree gchar *isbn = variable(body, "isbn13");

		if (g_strcmp0(isbn, "9780000000019") == 0 || g_strcmp0(isbn, "9780000000026") == 0)
			name = g_strdup("isbn-9100001.json");
		else if (g_strcmp0(isbn, "9780000000033") == 0 || g_strcmp0(isbn, "9780000000040") == 0)
			name = g_strdup("isbn-9100003.json");
		else
			name = g_strdup("isbn-none.json");
	} else {
		name = g_strdup("errors.json");
	}
	if (name != NULL)
		answer_file(answer, 200, name);
	add_headers(self, answer, FALSE);
}

static void
handle(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	AxisTestHardcover *self = user_data;
	g_autoptr(GHashTable) form = NULL;

	/* A cover, as the image host would give it. */
	if (strcmp(request->method, "GET") == 0 && g_str_has_prefix(request->path, "/editions/")) {
		g_mutex_lock(&self->lock);
		self->images++;
		if (axis_test_plex_request_header(request, "Authorization") != NULL)
			self->images_with_auth++;
		g_mutex_unlock(&self->lock);
		answer->status = 200;
		answer->content_type = g_strdup("image/png");
		answer->body = axis_test_meta_png();
		return;
	}
	if (strcmp(request->method, "POST") != 0) {
		answer->status = 405;
		return;
	}
	g_mutex_lock(&self->lock);
	if (strcmp(request->path, "/v1/graphql") == 0) {
		handle_query(self, request, answer);
	} else if (!form_of(request, &form)) {
		answer->status = 400;
	} else if (strcmp(request->path, "/oauth2/device") == 0) {
		if (g_strcmp0(g_hash_table_lookup(form, "scope"), AXIS_META_HARDCOVER_SCOPE) != 0)
			answer_file(answer, 400, "insufficient-scope.json");
		else if (g_strcmp0(g_hash_table_lookup(form, "client_id"), AXIS_BOOKS_HARDCOVER_CLIENT_ID) != 0)
			answer_json(answer, 401, g_bytes_new_static("{\"error\": \"invalid_client\"}", 27));
		else {
			self->device_used = FALSE;
			g_ptr_array_add(self->given, g_strdup(AXIS_TEST_HARDCOVER_DEVICE_CODE));
			answer_file(answer, 200, self->elsewhere ? "device-elsewhere.json" : "device.json");
		}
	} else if (strcmp(request->path, "/oauth2/token") == 0) {
		handle_token(self, form, answer);
	} else if (strcmp(request->path, "/oauth2/revoke") == 0) {
		const gchar *token = g_hash_table_lookup(form, "token");

		self->revokes++;
		if (token != NULL && g_strcmp0(token, self->refresh) == 0) {
			g_clear_pointer(&self->access, g_free);
			g_clear_pointer(&self->refresh, g_free);
		}
		answer_json(answer, 200, g_bytes_new_static("{}", 2));
	} else {
		answer->status = 404;
	}
	g_mutex_unlock(&self->lock);
}

AxisTestHardcover *
axis_test_hardcover_new(void)
{
	AxisTestHardcover *self = g_new0(AxisTestHardcover, 1);

	g_mutex_init(&self->lock);
	self->spent = g_ptr_array_new_with_free_func(g_free);
	self->given = g_ptr_array_new_with_free_func(g_free);
	self->asked = g_string_new(NULL);
	self->day_remaining = 4231;
	self->api = axis_test_plex_new();
	self->origin = axis_test_plex_base(self->api);
	self->info = *axis_meta_hardcover_get_info();
	self->info.api_origin = self->origin;
	self->info.image_origin = self->origin;
	/* The tests ask more than ten times in a row. */
	self->info.default_rate = 50.0;
	self->info.burst = 20;
	axis_test_plex_set_handler(self->api, handle, self);
	return self;
}

void
axis_test_hardcover_free(AxisTestHardcover *self)
{
	if (self == NULL)
		return;
	axis_test_plex_free(self->api);
	g_free(self->origin);
	g_free(self->access);
	g_free(self->refresh);
	g_free(self->series_body);
	g_free(self->author_body);
	g_free(self->work_body);
	g_free(self->books_body);
	g_clear_pointer(&self->searches, g_hash_table_unref);
	g_free(self->searched);
	g_string_free(self->asked, TRUE);
	g_ptr_array_unref(self->spent);
	g_ptr_array_unref(self->given);
	g_mutex_clear(&self->lock);
	g_free(self);
}

void
axis_test_hardcover_approve(AxisTestHardcover *self)
{
	g_mutex_lock(&self->lock);
	self->approved = TRUE;
	g_mutex_unlock(&self->lock);
}

void
axis_test_hardcover_deny(AxisTestHardcover *self)
{
	g_mutex_lock(&self->lock);
	self->denied = TRUE;
	g_mutex_unlock(&self->lock);
}

void
axis_test_hardcover_expire_access(AxisTestHardcover *self)
{
	g_mutex_lock(&self->lock);
	g_clear_pointer(&self->access, g_free);
	g_mutex_unlock(&self->lock);
}

void
axis_test_hardcover_set_modes(
	AxisTestHardcover     *self,
	AxisTestHardcoverMode  renew,
	AxisTestHardcoverMode  query
){
	g_mutex_lock(&self->lock);
	self->renew_mode = renew;
	self->query_mode = query;
	g_mutex_unlock(&self->lock);
}

guint
axis_test_hardcover_count(
	AxisTestHardcover *self,
	const guint       *counter
){
	guint value;

	g_mutex_lock(&self->lock);
	value = *counter;
	g_mutex_unlock(&self->lock);
	return value;
}

GPtrArray *
axis_test_hardcover_secrets(AxisTestHardcover *self)
{
	GPtrArray *copy = g_ptr_array_new_with_free_func(g_free);
	guint i;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->given->len; i++)
		g_ptr_array_add(copy, g_strdup(g_ptr_array_index(self->given, i)));
	g_mutex_unlock(&self->lock);
	return copy;
}

gchar *
axis_test_hardcover_refresh(AxisTestHardcover *self)
{
	gchar *token;

	g_mutex_lock(&self->lock);
	token = g_strdup(self->refresh);
	g_mutex_unlock(&self->lock);
	return token;
}

gboolean
axis_test_hardcover_wait_state(
	AxisMeta            *meta,
	AxisMetaSigninState  state,
	guint                ms
){
	gint64 until = g_get_monotonic_time() + (gint64)ms * 1000;

	for (;;) {
		AxisMetaSigninStatus status;
		gboolean there;

		axis_meta_signin_get_status(meta, AXIS_META_HARDCOVER_NAME, &status);
		there = status.state == state;
		axis_meta_signin_status_clear(&status);
		if (there)
			return TRUE;
		if (g_get_monotonic_time() >= until)
			return FALSE;
		while (g_main_context_iteration(NULL, FALSE))
			;
		g_usleep(10000);
	}
}

void
axis_test_hardcover_sign_in(
	AxisTestHardcover *self,
	AxisMeta          *meta
){
	g_autoptr(GError) error = NULL;

	if (!axis_meta_signin_start(meta, AXIS_META_HARDCOVER_NAME, &error))
		g_error("the sign-in did not start: %s", error->message);
	axis_test_hardcover_approve(self);
	if (!axis_test_hardcover_wait_state(meta, AXIS_META_SIGNIN_SIGNED_IN, 10000))
		g_error("the sign-in did not end signed in");
}
