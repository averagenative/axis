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
	if (take_one(&self->hanging)) {
		answer->hang = TRUE;
		return;
	}
	if (g_strcmp0(g_atomic_pointer_get(&self->failing_path), path) == 0 || take_one(&self->failing)) {
		answer_text(answer, 500, "{\"error\": \"a made-up failure\"}");
		return;
	}
	if (take_one(&self->unreadable)) {
		answer_text(answer, 200, "{\"id\": 5, \"name\": []}");
		return;
	}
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
