/*
 * fuzz-meta-hardcover.c - libFuzzer target for the Hardcover provider's
 * reading of Hardcover's answers (meta/axis-meta-hardcover-parse.h) and of
 * the sign-in's answers and headers (meta/axis-meta-oauth-parse.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The first byte chooses what is read ('0' a work, '1' a search's ids, '2'
 * the books of a search, '3' an ISBN's book, '4' the device answer, '5' the
 * token answer, '6' an error answer's start, '7' the two RateLimit headers,
 * the first line the policy, '8' a series' books, '9' a page of an author's
 * works); the rest is the input.  Whatever it is, the
 * reader returns without crashing or allocating without bound, and what it
 * returns passes the checks the store applies before anything is kept:
 * axis_meta_title_check() and axis_meta_book_check() for every work.  A
 * failure of a GraphQL answer is always %AXIS_META_ERROR_UNREADABLE,
 * %AXIS_META_ERROR_UNAVAILABLE (an answer with a GraphQL error that is not
 * about the question's shape), or %AXIS_META_ERROR_NOT_FOUND for a work that
 * is not there, and returns nothing, with nothing left out.  What a reader
 * left out of an answer it read is told within bounds: a count and the
 * first reason, valid UTF-8, short and free of control characters, and the
 * works among them no more than the count.  A sign-in's answer read is within the limits the sign-in keeps
 * (a code a person can type, https addresses, tokens of printable
 * characters that differ); one not read leaves nothing behind.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "meta/axis-meta-book.h"
#include "meta/axis-meta-hardcover-parse.h"
#include "meta/axis-meta-model.h"
#include "meta/axis-meta-oauth-parse.h"
#include "meta/axis-meta-provider.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define ASKED "9100003"

static const gint64 search_ids[] = { 9100003, 9100001, 9100004, 9100099 };

/* A failure: one of the errors a reader gives, a message of bounded
 * clean text, and nothing left out told. */
static void
check_failure(
	GError                   *error,
	gboolean                  may_be_missing,
	AxisMetaHardcoverLeftOut *left
){
	if (error == NULL || error->domain != AXIS_META_ERROR ||
	    (error->code != AXIS_META_ERROR_UNREADABLE && error->code != AXIS_META_ERROR_UNAVAILABLE &&
	     !(may_be_missing && error->code == AXIS_META_ERROR_NOT_FOUND)) ||
	    error->message == NULL || !g_utf8_validate(error->message, -1, NULL) || strlen(error->message) > 2000)
		abort();
	g_error_free(error);
	axis_meta_hardcover_left_out_clear(left);
}

/* What a reader left out: a count, the first reason when there is one,
 * and no more works than entries. */
static void
check_left_out(AxisMetaHardcoverLeftOut *left)
{
	const gchar *p;

	if (left->works > left->count || (left->count > 0) != (left->why != NULL) || left->id < 0)
		abort();
	if (left->why != NULL) {
		if (!g_utf8_validate(left->why, -1, NULL) || strlen(left->why) > 2000 || left->why[0] == '\0')
			abort();
		for (p = left->why; *p != '\0'; p++) {
			if ((guchar)*p < 0x20 || *p == 0x7f)
				abort();
		}
	}
	axis_meta_hardcover_left_out_clear(left);
	if (left->count != 0 || left->why != NULL)
		abort();
}

static void
check_title(
	const AxisMetaTitle *title,
	gboolean             detail
){
	guint i;

	if (title == NULL || title->kind != AXIS_META_KIND_BOOK || title->detail != detail || title->book == NULL ||
	    !axis_meta_title_check(title, AXIS_META_HARDCOVER_NAME, NULL) ||
	    !axis_meta_book_check(title->book, AXIS_META_HARDCOVER_NAME, NULL))
		abort();
	/* A cover is kept only from Hardcover's image host, as a path. */
	if (!axis_meta_hardcover_id_valid(title->provider_id) ||
	    (title->poster_ref != NULL && !axis_meta_image_ref_valid(title->poster_ref)))
		abort();
	for (i = 0; title->book->series != NULL && i < title->book->series->len; i++) {
		const AxisMetaBookSeries *series = g_ptr_array_index(title->book->series, i);

		if (series->name == NULL || (series->position != NULL && !axis_meta_book_position_valid(series->position)) ||
		    (series->main && (series->position == NULL || !axis_meta_book_position_whole(series->position))))
			abort();
	}
}

static void
check_work(
	const gchar *text,
	gsize        length
){
	AxisMetaHardcoverLeftOut left = { 0 };
	AxisMetaTitle *title = NULL;
	GError *error = NULL;
	gint64 canonical = -1;

	if (!axis_meta_hardcover_parse_work(text, length, ASKED, &title, &canonical, &left, &error)) {
		if (title != NULL || left.count != 0)
			abort();
		check_failure(error, TRUE, &left);
		return;
	}
	if (error != NULL || canonical < 0 || canonical == 9100003 || left.works != 0)
		abort();
	check_left_out(&left);
	check_title(title, TRUE);
	if (strcmp(title->provider_id, ASKED) != 0)
		abort();
	axis_meta_title_free(title);
}

static void
check_search(
	const gchar *text,
	gsize        length
){
	AxisMetaHardcoverLeftOut left = { 0 };
	GArray *ids = NULL;
	GError *error = NULL;
	gint64 found = -2;
	guint i;
	guint j;

	if (!axis_meta_hardcover_parse_search(text, length, &ids, &found, &left, &error)) {
		if (ids != NULL || left.count != 0)
			abort();
		check_failure(error, FALSE, &left);
		return;
	}
	if (error != NULL || ids == NULL || ids->len > AXIS_META_MAX_RESULTS || found < -1 || found > 1000000000)
		abort();
	check_left_out(&left);
	for (i = 0; i < ids->len; i++) {
		gint64 id = g_array_index(ids, gint64, i);

		if (id < 1 || id > G_GINT64_CONSTANT(999999999999))
			abort();
		for (j = 0; j < i; j++) {
			if (g_array_index(ids, gint64, j) == id)
				abort();
		}
	}
	g_array_unref(ids);
}

static void
check_books(
	const gchar *text,
	gsize        length
){
	AxisMetaHardcoverLeftOut left = { 0 };
	GArray *ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	GPtrArray *titles = NULL;
	GError *error = NULL;
	guint i;

	g_array_append_vals(ids, search_ids, G_N_ELEMENTS(search_ids));
	if (!axis_meta_hardcover_parse_books(text, length, ids, &titles, &left, &error)) {
		if (titles != NULL || left.count != 0)
			abort();
		check_failure(error, FALSE, &left);
	} else {
		if (error != NULL || titles == NULL || titles->len > ids->len || left.works != left.count)
			abort();
		check_left_out(&left);
		for (i = 0; i < titles->len; i++) {
			const AxisMetaTitle *title = g_ptr_array_index(titles, i);
			gint64 id;

			check_title(title, FALSE);
			id = g_ascii_strtoll(title->provider_id, NULL, 10);
			if (id != search_ids[0] && id != search_ids[1] && id != search_ids[2] && id != search_ids[3])
				abort();
		}
		g_ptr_array_unref(titles);
	}
	g_array_unref(ids);
}

static void
check_isbn(
	const gchar *text,
	gsize        length
){
	AxisMetaHardcoverLeftOut left = { 0 };
	GError *error = NULL;
	gint64 book = -1;

	if (!axis_meta_hardcover_parse_isbn(text, length, &book, &left, &error)) {
		if (book != 0 || left.count != 0)
			abort();
		check_failure(error, FALSE, &left);
		return;
	}
	if (error != NULL || book < 0 || left.works != 0)
		abort();
	check_left_out(&left);
}

static gboolean
https_link(const gchar *link)
{
	return link != NULL && g_str_has_prefix(link, "https://") && strlen(link) <= AXIS_META_OAUTH_MAX_LINK_BYTES &&
		strpbrk(link, "\"<> ") == NULL;
}

static void
check_device(
	const gchar *text,
	gsize        length
){
	AxisMetaOauthDevice device;
	const gchar *p;

	if (!axis_meta_oauth_parse_device(text, length, &device)) {
		if (device.device_code != NULL || device.user_code != NULL || device.verification_uri != NULL ||
		    device.verification_uri_complete != NULL)
			abort();
		return;
	}
	if (device.device_code == NULL || device.user_code == NULL || !https_link(device.verification_uri) ||
	    (device.verification_uri_complete != NULL && !https_link(device.verification_uri_complete)) ||
	    device.expires_in < 1 || device.expires_in > 86400 || device.interval < 1 || device.interval > 300 ||
	    strlen(device.user_code) > AXIS_META_OAUTH_MAX_USER_CODE || device.user_code[0] == '\0' ||
	    strlen(device.device_code) > AXIS_META_OAUTH_MAX_SECRET_BYTES)
		abort();
	for (p = device.user_code; *p != '\0'; p++) {
		if (!g_ascii_isupper(*p) && !g_ascii_isdigit(*p) && *p != '-')
			abort();
	}
	axis_meta_oauth_device_clear(&device);
	if (device.device_code != NULL)
		abort();
}

static gboolean
token_shaped(const gchar *token)
{
	const gchar *p;
	gsize n;

	if (token == NULL)
		return FALSE;
	n = strlen(token);
	if (n < 8 || n > AXIS_META_OAUTH_MAX_SECRET_BYTES)
		return FALSE;
	for (p = token; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f || *p == '"' || *p == '\\')
			return FALSE;
	}
	return TRUE;
}

static void
check_tokens(
	const gchar *text,
	gsize        length
){
	AxisMetaOauthTokens tokens;

	if (!axis_meta_oauth_parse_tokens(text, length, &tokens)) {
		if (tokens.access_token != NULL || tokens.refresh_token != NULL)
			abort();
		return;
	}
	if (!token_shaped(tokens.access_token) || !token_shaped(tokens.refresh_token) ||
	    strcmp(tokens.access_token, tokens.refresh_token) == 0 || tokens.expires_in < 60 ||
	    tokens.expires_in > 31536000)
		abort();
	axis_meta_oauth_tokens_clear(&tokens);
	if (tokens.access_token != NULL || tokens.refresh_token != NULL)
		abort();
}

/* A series' books (a followed series): every one a brief work, none
 * twice, the series the one asked for, a main one at a whole place. */
static void
check_series(
	const gchar *text,
	gsize        length
){
	AxisMetaHardcoverLeftOut left = { 0 };
	AxisMetaSeriesList *list = NULL;
	GError *error = NULL;
	guint i;

	if (!axis_meta_hardcover_parse_series(text, length, "7100001", &list, &left, &error)) {
		if (list != NULL || left.count != 0)
			abort();
		check_failure(error, TRUE, &left);
		return;
	}
	/* A list that left a work out is cut: nothing is taken out by it. */
	if (error != NULL || list == NULL || list->series == NULL || list->series->name == NULL ||
	    list->titles->len != list->places->len || list->titles->len == 0 || (left.works > 0 && !list->cut))
		abort();
	check_left_out(&left);
	for (i = 0; i < list->titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(list->titles, i);
		const AxisMetaBookSeries *place = g_ptr_array_index(list->places, i);
		guint j;

		check_title(title, FALSE);
		if ((place->position != NULL && !axis_meta_book_position_valid(place->position)) ||
		    (place->main && (place->position == NULL || !axis_meta_book_position_whole(place->position))))
			abort();
		for (j = 0; j < i; j++) {
			if (strcmp(((const AxisMetaTitle *)g_ptr_array_index(list->titles, j))->provider_id,
			        title->provider_id) == 0)
				abort();
		}
	}
	axis_meta_series_list_free(list);
}

/* A page of an author's works (a followed author). */
static void
check_author_works(
	const gchar *text,
	gsize        length
){
	AxisMetaHardcoverLeftOut left = { 0 };
	GPtrArray *titles = NULL;
	GError *error = NULL;
	guint entries = 0;
	guint i;

	if (!axis_meta_hardcover_parse_author_works(text, length, &titles, &entries, &left, &error)) {
		if (titles != NULL || left.count != 0)
			abort();
		check_failure(error, FALSE, &left);
		return;
	}
	if (error != NULL || titles == NULL || titles->len + left.works > entries)
		abort();
	check_left_out(&left);
	for (i = 0; i < titles->len; i++)
		check_title(g_ptr_array_index(titles, i), FALSE);
	g_ptr_array_unref(titles);
}

static void
check_error(
	const gchar *data,
	gsize        length
){
	gchar *text = g_strndup(data, length);
	AxisMetaOauthError said = axis_meta_oauth_error_of(text);

	if (said < AXIS_META_OAUTH_ERROR_NONE || said > AXIS_META_OAUTH_ERROR_OTHER)
		abort();
	g_free(text);
}

static void
check_limits(
	const gchar *data,
	gsize        length
){
	gchar *text = g_strndup(data, length);
	gchar *newline = strchr(text, '\n');
	const gchar *ratelimit = NULL;
	AxisMetaRatelimit limits;

	if (newline != NULL) {
		*newline = '\0';
		ratelimit = newline + 1;
	}
	if (axis_meta_ratelimit_parse(text, ratelimit, &limits)) {
		if (limits.day_limit < -1 || limits.day_remaining < -1 || limits.day_reset_s < -1 ||
		    limits.minute_limit < -1 || limits.minute_window_s < -1 || limits.burst < -1 ||
		    limits.minute_remaining < -1 || limits.minute_reset_s < -1)
			abort();
	}
	g_free(text);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const gchar *text;
	gsize length;

	if (size < 1 || size > 1 << 20)
		return 0;
	text = (const gchar *)data + 1;
	length = size - 1;
	switch (data[0]) {
	case '0':
		check_work(text, length);
		break;
	case '1':
		check_search(text, length);
		break;
	case '2':
		check_books(text, length);
		break;
	case '3':
		check_isbn(text, length);
		break;
	case '4':
		check_device(text, length);
		break;
	case '5':
		check_tokens(text, length);
		break;
	case '6':
		check_error(text, length);
		break;
	case '7':
		check_limits(text, length);
		break;
	case '8':
		check_series(text, length);
		break;
	case '9':
		check_author_works(text, length);
		break;
	default:
		break;
	}
	return 0;
}
