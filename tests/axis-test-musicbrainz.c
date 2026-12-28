/*
 * axis-test-musicbrainz.c - a stand-in MusicBrainz for the Music module's
 * tests (axis-test-musicbrainz.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-musicbrainz.h"

#include <stdlib.h>
#include <string.h>

#include "meta/axis-meta-musicbrainz.h"

#define DIR "tests/fixtures/musicbrainz/"

static void
answer_text(
	AxisTestPlexAnswer *answer,
	guint               status,
	const gchar        *text
){
	answer->status = status;
	answer->content_type = g_strdup("application/json");
	answer->body = g_bytes_new(text, strlen(text));
}

static void
answer_fixture(
	AxisTestPlexAnswer *answer,
	const gchar        *name
){
	g_autofree gchar *path = g_strconcat(DIR, name, NULL);
	gchar *text = NULL;
	gsize length = 0;

	if (!g_file_get_contents(path, &text, &length, NULL))
		g_error("the fixture %s cannot be read", path);
	answer->status = 200;
	answer->content_type = g_strdup("application/json");
	answer->body = g_bytes_new_take(text, length);
}

static gboolean
take_one(gint *counter)
{
	gint left;

	do {
		left = g_atomic_int_get(counter);
		if (left <= 0)
			return FALSE;
	} while (!g_atomic_int_compare_and_exchange(counter, left, left - 1));
	return TRUE;
}

typedef struct
{
	gchar  *path;
	gchar  *query_part;
	guint   status;
	gchar  *body;
} Answer;

static void
answer_free(gpointer data)
{
	Answer *answer = data;

	g_free(answer->path);
	g_free(answer->query_part);
	g_free(answer->body);
	g_free(answer);
}

/* A test's own answer for the request, if it gave one. */
static gboolean
answer_own(
	AxisTestMusicBrainz *self,
	const gchar         *path,
	const gchar         *query,
	AxisTestPlexAnswer  *answer
){
	gboolean found = FALSE;
	guint i;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->answers->len && !found; i++) {
		const Answer *own = g_ptr_array_index(self->answers, i);

		if (strcmp(own->path, path) != 0 || (own->query_part != NULL && strstr(query, own->query_part) == NULL))
			continue;
		answer_text(answer, own->status, own->body);
		found = TRUE;
	}
	g_mutex_unlock(&self->lock);
	return found;
}

/* The next place of the pattern of busy answers, '.' past its end.  (The stand-in answers one request at a time.) */
static gchar
pattern_next(AxisTestMusicBrainz *self)
{
	const gchar *pattern = g_atomic_pointer_get(&self->busy_pattern);
	gint at;

	if (pattern == NULL)
		return '.';
	at = g_atomic_int_get(&self->busy_at);
	if ((gsize)at >= strlen(pattern))
		return '.';
	g_atomic_int_inc(&self->busy_at);
	return pattern[at];
}

static void
turn_away(
	AxisTestMusicBrainz *self,
	AxisTestPlexAnswer  *answer,
	gint                 wait_s
){
	const gchar *zone = g_atomic_pointer_get(&self->busy_zone);

	g_atomic_int_inc(&self->turned_away);
	answer_text(answer, 503, "{\"error\": \"a made-up slow-down\"}");
	answer->headers = g_new0(gchar *, 5);
	answer->headers[0] = g_strdup("Retry-After");
	answer->headers[1] = g_strdup_printf("%d", wait_s);
	if (zone != NULL) {
		answer->headers[2] = g_strdup("X-RateLimit-Zone");
		answer->headers[3] = g_strdup(zone);
	}
}

static void
handle(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	AxisTestMusicBrainz *self = user_data;
	const gchar *path = request->path;
	const gchar *query = request->query != NULL ? request->query : "";

	g_atomic_int_inc(&self->requests);
	if (take_one(&self->slow))
		g_usleep((gulong)g_atomic_int_get(&self->slow_ms) * 1000);
	if (take_one(&self->hanging)) {
		answer->hang = TRUE;
		return;
	}
	if (g_atomic_int_get(&self->busy) > 0 && !take_one(&self->busy_skip) && take_one(&self->busy)) {
		turn_away(self, answer, g_atomic_int_get(&self->busy_wait_s));
		return;
	}
	switch (pattern_next(self)) {
	case 'x':
		turn_away(self, answer, 0);
		return;
	case 'h':
		answer->hang = TRUE;
		return;
	default:
		break;
	}
	if (g_strcmp0(g_atomic_pointer_get(&self->failing_path), path) == 0 || take_one(&self->failing)) {
		answer_text(answer, 500, "{\"error\": \"a made-up failure\"}");
		return;
	}
	if (take_one(&self->unreadable)) {
		answer_text(answer, 200, "{\"id\": 5, \"name\": []}");
		return;
	}
	if (answer_own(self, path, query, answer))
		return;
	if (strcmp(path, "/ws/2/artist") == 0) {
		answer_fixture(answer, "artist-search.json");
	} else if (strcmp(path, "/ws/2/artist/" AXIS_TEST_MB_A1) == 0) {
		answer_fixture(answer, "artist-a1.json");
	} else if (strcmp(path, "/ws/2/release-group") == 0 && strstr(query, "artist=" AXIS_TEST_MB_A1) != NULL) {
		const gchar *offset = strstr(query, "&offset=");
		g_autofree gchar *name = g_strdup_printf("groups-a1-%d.json", offset != NULL ? atoi(offset + 8) : 0);

		answer_fixture(answer, name);
	} else if (strcmp(path, "/ws/2/release-group") == 0 && strstr(query, "artist=") != NULL) {
		answer_text(answer, 200, "{\"release-group-count\": 0, \"release-group-offset\": 0, \"release-groups\": []}");
	} else if (strcmp(path, "/ws/2/release-group") == 0) {
		answer_fixture(answer, g_atomic_int_get(&self->various) ? "group-search-various.json" :
			g_atomic_int_get(&self->single) ? "group-search-single.json" :
			g_atomic_int_get(&self->two_groups) ? "group-search-two.json" : "group-search.json");
	} else if (strcmp(path, "/ws/2/release-group/" AXIS_TEST_MB_B1) == 0) {
		answer_fixture(answer, "group-b1.json");
	} else if (strcmp(path, "/ws/2/release-group/" AXIS_TEST_MB_B2) == 0) {
		answer_fixture(answer, "group-b2.json");
	} else if (strcmp(path, "/ws/2/release") == 0 && strstr(query, "release-group=" AXIS_TEST_MB_B1) != NULL) {
		answer_fixture(answer, "releases-b1-0.json");
	} else if (strcmp(path, "/ws/2/release") == 0 && strstr(query, "release-group=" AXIS_TEST_MB_B2) != NULL) {
		answer_fixture(answer, "releases-b2-0.json");
	} else if (strcmp(path, "/ws/2/release") == 0 && strstr(query, "release-group=" AXIS_TEST_MB_B10) != NULL) {
		answer_fixture(answer, "releases-b10-0.json");
	} else if (strcmp(path, "/ws/2/release") == 0 && strstr(query, "release-group=" AXIS_TEST_MB_B11) != NULL) {
		answer_fixture(answer, "releases-b11-0.json");
	} else if (strcmp(path, "/ws/2/release") == 0 && strstr(query, "release-group=" AXIS_TEST_MB_B12) != NULL) {
		answer_fixture(answer, "releases-b12-0.json");
	} else if (strcmp(path, "/ws/2/release") == 0) {
		answer_text(answer, 200, "{\"release-count\": 0, \"release-offset\": 0, \"releases\": []}");
	} else if (strcmp(path, "/ws/2/release/" AXIS_TEST_MB_C1) == 0) {
		answer_fixture(answer, "release-c1.json");
	} else if (strcmp(path, "/ws/2/recording") == 0) {
		answer_fixture(answer, "recording-search.json");
	} else {
		answer_text(answer, 404, "{\"error\": \"Not Found\"}");
	}
}

AxisTestMusicBrainz *
axis_test_musicbrainz_new(void)
{
	AxisTestMusicBrainz *self = g_new0(AxisTestMusicBrainz, 1);

	g_mutex_init(&self->lock);
	self->answers = g_ptr_array_new_with_free_func(answer_free);
	self->api = axis_test_plex_new();
	self->images = axis_test_plex_new();
	self->api_origin = axis_test_plex_base(self->api);
	self->image_origin = axis_test_plex_base(self->images);
	self->info = *axis_meta_musicbrainz_get_info();
	self->info.api_origin = self->api_origin;
	self->info.image_origin = self->image_origin;
	/* The stand-in for the Internet Archive's hosts listens on loopback. */
	self->image_hosts[0] = "127.0.0.1";
	self->image_hosts[1] = NULL;
	self->info.image_hosts = self->image_hosts;
	/* So that a list of three pages does not take three seconds. */
	self->info.default_rate = 50.0;
	self->info.max_rate = 50.0;
	self->info.burst = 5;
	axis_test_plex_set_handler(self->api, handle, self);
	return self;
}

void
axis_test_musicbrainz_free(AxisTestMusicBrainz *self)
{
	if (self == NULL)
		return;
	axis_test_plex_free(self->api);
	axis_test_plex_free(self->images);
	g_free(self->api_origin);
	g_free(self->image_origin);
	g_ptr_array_unref(self->answers);
	g_mutex_clear(&self->lock);
	g_free(self);
}

guint
axis_test_musicbrainz_requests(AxisTestMusicBrainz *self)
{
	return (guint)g_atomic_int_get(&self->requests);
}

void
axis_test_musicbrainz_unreadable(
	AxisTestMusicBrainz *self,
	gint                 n
){
	g_atomic_int_set(&self->unreadable, n);
}

void
axis_test_musicbrainz_failing(
	AxisTestMusicBrainz *self,
	gint                 n
){
	g_atomic_int_set(&self->failing, n);
}

void
axis_test_musicbrainz_hanging(
	AxisTestMusicBrainz *self,
	gint                 n
){
	g_atomic_int_set(&self->hanging, n);
}

void
axis_test_musicbrainz_busy(
	AxisTestMusicBrainz *self,
	gint                 skip,
	gint                 n,
	gint                 wait_s
){
	g_atomic_int_set(&self->busy_wait_s, wait_s);
	g_atomic_int_set(&self->busy_skip, skip);
	g_atomic_int_set(&self->busy, n);
}

void
axis_test_musicbrainz_busy_zone(
	AxisTestMusicBrainz *self,
	const gchar         *zone
){
	g_atomic_pointer_set(&self->busy_zone, (gpointer)zone);
}

void
axis_test_musicbrainz_busy_pattern(
	AxisTestMusicBrainz *self,
	const gchar         *pattern
){
	g_atomic_pointer_set(&self->busy_pattern, NULL);
	g_atomic_int_set(&self->busy_at, 0);
	g_atomic_pointer_set(&self->busy_pattern, (gpointer)pattern);
}

void
axis_test_musicbrainz_slow(
	AxisTestMusicBrainz *self,
	gint                 n,
	gint                 ms
){
	g_atomic_int_set(&self->slow_ms, ms);
	g_atomic_int_set(&self->slow, n);
}

void
axis_test_musicbrainz_answer(
	AxisTestMusicBrainz *self,
	const gchar         *path,
	const gchar         *query_part,
	guint                status,
	const gchar         *body
){
	Answer *own = g_new0(Answer, 1);

	own->path = g_strdup(path);
	own->query_part = g_strdup(query_part);
	own->status = status;
	own->body = g_strdup(body);
	g_mutex_lock(&self->lock);
	g_ptr_array_add(self->answers, own);
	g_mutex_unlock(&self->lock);
}

void
axis_test_musicbrainz_answers_clear(AxisTestMusicBrainz *self)
{
	g_mutex_lock(&self->lock);
	g_ptr_array_set_size(self->answers, 0);
	g_mutex_unlock(&self->lock);
}
