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

/* ── A test's own albums, searched as MusicBrainz searches ──────── */

typedef struct
{
	guint      n;
	guint      artist_n;	/* its artist's number, from 1: the albums by one name have one */
	gchar     *title;
	gchar     *artist;
	GPtrArray *releases;	/* the JSON of each */
} Group;

static void
group_free(gpointer data)
{
	Group *group = data;

	g_free(group->title);
	g_free(group->artist);
	g_ptr_array_unref(group->releases);
	g_free(group);
}

/* The words of @text as MusicBrainz's search makes them: a full stop between
 * two letters is in the word. */
static GPtrArray *
search_words(const gchar *text)
{
	GPtrArray *words = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *lower = g_utf8_strdown(text, -1);
	g_autoptr(GString) word = g_string_new(NULL);
	const gchar *p;

	for (p = lower; ; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (c != 0 && (g_unichar_isalnum(c) || (c == '.' && word->len > 0 && g_unichar_isalpha(g_utf8_get_char(p + 1))))) {
			g_string_append_unichar(word, c);
			continue;
		}
		if (word->len > 0)
			g_ptr_array_add(words, g_strdup(word->str));
		g_string_truncate(word, 0);
		if (c == 0)
			break;
	}
	return words;
}

/* Whether the words of @phrase are in @text one after another. */
static gboolean
phrase_in(
	const gchar *phrase,
	const gchar *text
){
	g_autoptr(GPtrArray) wanted = search_words(phrase);
	g_autoptr(GPtrArray) there = search_words(text);
	guint i;
	guint k;

	for (i = 0; wanted->len > 0 && i + wanted->len <= there->len; i++) {
		for (k = 0; k < wanted->len && strcmp(g_ptr_array_index(wanted, k), g_ptr_array_index(there, i + k)) == 0; k++)
			;
		if (k == wanted->len)
			return TRUE;
	}
	return FALSE;
}

/* Whether @field ("\"a b\"", "(a AND b)" or "((a AND b) OR (c))") matches
 * @text. */
static gboolean
field_matches(
	const gchar *field,
	const gchar *text
){
	g_auto(GStrv) any = NULL;
	guint i;
	guint k;

	if (field[0] == '"')
		return phrase_in(field, text);
	any = g_strsplit(field, " OR ", -1);
	for (i = 0; any[i] != NULL; i++) {
		g_auto(GStrv) all = g_strsplit(any[i], " AND ", -1);

		for (k = 0; all[k] != NULL && phrase_in(all[k], text); k++)
			;
		if (all[k] == NULL)
			return TRUE;
	}
	return FALSE;
}

static gchar *
credit_json(const Group *group)
{
	return g_strdup_printf("[{\"name\": \"%s\", \"joinphrase\": \"\", \"artist\": {\"id\":"
		" \"a5000000-0000-4000-8000-%012u\", \"name\": \"%s\", \"sort-name\": \"%s\", \"disambiguation\":"
		" \"\"}}]", group->artist, group->artist_n, group->artist, group->artist);
}

static gchar *
group_json(const Group *group)
{
	g_autofree gchar *credit = credit_json(group);

	return g_strdup_printf("{\"id\": \"b5000000-0000-4000-8000-%012u\", \"title\": \"%s\", \"primary-type\": \"Album\","
		" \"secondary-types\": [], \"first-release-date\": \"1986-01-01\", \"disambiguation\": \"\", \"score\": 100,"
		" \"count\": 1, \"artist-credit\": %s}", group->n, group->title, credit);
}

/* How many of the words of @field, "(a OR b OR c)", @text has. */
static guint
words_held(
	const gchar *field,
	const gchar *text
){
	g_auto(GStrv) any = g_strsplit(field, " OR ", -1);
	guint held = 0;
	guint i;

	for (i = 0; any[i] != NULL; i++)
		held += phrase_in(any[i], text) ? 1 : 0;
	return held;
}

/* The albums of the artist with the id @mbid, those whose titles have the
 * most of the words of @field first, and none that has none of them; every
 * one, in the order they were given, for a %NULL @field.  In JSON, onto
 * @out; how many. */
static guint
groups_of_artist(
	AxisTestMusicBrainz *self,
	const gchar         *mbid,
	const gchar         *field,
	GString             *out
){
	guint most = 0;
	guint found = 0;
	guint held;
	guint i;

	for (i = 0; field != NULL && i < self->groups->len; i++)
		most = MAX(most, words_held(field, ((const Group *)g_ptr_array_index(self->groups, i))->title));
	for (held = most; held > 0 || (field == NULL && found == 0); held--) {
		for (i = 0; i < self->groups->len; i++) {
			const Group *group = g_ptr_array_index(self->groups, i);
			g_autofree gchar *own = g_strdup_printf("a5000000-0000-4000-8000-%012u", group->artist_n);
			g_autofree gchar *json = NULL;

			if (!g_str_has_prefix(mbid, own) || (field != NULL && words_held(field, group->title) != held))
				continue;
			json = group_json(group);
			g_string_append_printf(out, "%s%s", found++ > 0 ? ", " : "", json);
		}
		if (field == NULL)
			break;
	}
	return found;
}

/* The answer from the test's own albums, when it has any and the request is
 * for one of them. */
static gboolean
answer_groups(
	AxisTestMusicBrainz *self,
	const gchar         *path,
	const gchar         *query,
	AxisTestPlexAnswer  *answer
){
	g_autoptr(GString) out = g_string_new(NULL);
	gboolean done = FALSE;
	guint i;
	guint k;

	g_mutex_lock(&self->lock);
	/* An artist's list, on one page. */
	if (self->groups->len > 0 && strcmp(path, "/ws/2/release-group") == 0 && g_str_has_prefix(query, "artist=a5")) {
		const guint found = groups_of_artist(self, query + strlen("artist="), NULL, out);
		g_autofree gchar *body = g_strdup_printf("{\"release-group-count\": %u, \"release-group-offset\": 0,"
			" \"release-groups\": [%s]}", found, out->str);

		answer_text(answer, 200, body);
		done = TRUE;
	}
	if (self->groups->len > 0 && strcmp(path, "/ws/2/release-group") == 0 && g_str_has_prefix(query, "query=")) {
		const gchar *end = strchr(query, '&');
		g_autofree gchar *text = g_uri_unescape_segment(query + 6, end, NULL);
		gchar *artist = text != NULL ? strstr(text, " AND artist:") : NULL;
		gchar *by_id = text != NULL ? strstr(text, " AND arid:") : NULL;
		guint found = 0;

		if (by_id != NULL && g_str_has_prefix(text, "releasegroup:")) {
			*by_id = '\0';
			found = groups_of_artist(self, by_id + strlen(" AND arid:"), text + strlen("releasegroup:"), out);
			g_clear_pointer(&text, g_free);
			artist = NULL;
		}

		if (artist != NULL) {
			*artist = '\0';
			artist += strlen(" AND artist:");
		}
		for (i = 0; text != NULL && g_str_has_prefix(text, "releasegroup:") && i < self->groups->len; i++) {
			const Group *group = g_ptr_array_index(self->groups, i);
			g_autofree gchar *json = NULL;

			if (!field_matches(text + strlen("releasegroup:"), group->title) ||
			    (artist != NULL && !field_matches(artist, group->artist)))
				continue;
			json = group_json(group);
			g_string_append_printf(out, "%s%s", found++ > 0 ? ", " : "", json);
		}
		{
			g_autofree gchar *body = g_strdup_printf("{\"created\": \"2026-12-24T00:00:00.000Z\", \"count\": %u,"
				" \"offset\": 0, \"release-groups\": [%s]}", found, out->str);

			answer_text(answer, 200, body);
		}
		done = TRUE;
	}
	for (i = 0; !done && i < self->groups->len; i++) {
		const Group *group = g_ptr_array_index(self->groups, i);
		g_autofree gchar *browse = g_strdup_printf("release-group=b5000000-0000-4000-8000-%012u", group->n);

		if (strcmp(path, "/ws/2/release") == 0 && strstr(query, browse) != NULL) {
			for (k = 0; k < group->releases->len; k++)
				g_string_append_printf(out, "%s%s}", k > 0 ? ", " : "", (gchar *)g_ptr_array_index(group->releases, k));
			{
				g_autofree gchar *body = g_strdup_printf("{\"release-count\": %u, \"release-offset\": 0, \"releases\":"
					" [%s]}", group->releases->len, out->str);

				answer_text(answer, 200, body);
			}
			done = TRUE;
		}
		for (k = 0; !done && k < group->releases->len; k++) {
			g_autofree gchar *look = g_strdup_printf("/ws/2/release/c5000000-0000-4000-8000-%06u%06u", group->n, k + 1);
			g_autofree gchar *json = group_json(group);
			g_autofree gchar *body = NULL;

			if (strcmp(path, look) != 0)
				continue;
			body = g_strdup_printf("%s, \"release-group\": %s}", (gchar *)g_ptr_array_index(group->releases, k), json);
			answer_text(answer, 200, body);
			done = TRUE;
		}
	}
	g_mutex_unlock(&self->lock);
	return done;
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
	{
		const gchar *always = g_atomic_pointer_get(&self->busy_path);

		if (always != NULL && (strcmp(always, "*") == 0 || strcmp(always, path) == 0)) {
			turn_away(self, answer, 0);
			return;
		}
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
	if (answer_own(self, path, query, answer) || answer_groups(self, path, query, answer))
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
	self->groups = g_ptr_array_new_with_free_func(group_free);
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
	g_ptr_array_unref(self->groups);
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
axis_test_musicbrainz_group(
	AxisTestMusicBrainz *self,
	guint                n,
	const gchar         *title,
	const gchar         *artist
){
	Group *group = g_new0(Group, 1);
	guint artists = 0;
	guint i;

	group->n = n;
	group->title = g_strdup(title);
	group->artist = g_strdup(artist);
	group->releases = g_ptr_array_new_with_free_func(g_free);
	g_mutex_lock(&self->lock);
	for (i = 0; i < self->groups->len; i++) {
		const Group *other = g_ptr_array_index(self->groups, i);

		artists = MAX(artists, other->artist_n);
		if (strcmp(other->artist, artist) == 0)
			group->artist_n = other->artist_n;
	}
	if (group->artist_n == 0)
		group->artist_n = artists + 1;
	g_ptr_array_add(self->groups, group);
	g_mutex_unlock(&self->lock);
}

void
axis_test_musicbrainz_release(
	AxisTestMusicBrainz *self,
	guint                n,
	const gchar         *status,
	gboolean             video,
	const gchar *const  *songs,
	const gint64        *lengths,
	guint                n_songs
){
	g_autoptr(GString) out = g_string_new(NULL);
	guint i;
	guint k;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->groups->len; i++) {
		Group *group = g_ptr_array_index(self->groups, i);
		g_autofree gchar *credit = NULL;

		if (group->n != n)
			continue;
		credit = credit_json(group);
		g_string_append_printf(out, "{\"id\": \"c5000000-0000-4000-8000-%06u%06u\", \"title\": \"%s\", \"status\":"
			" \"%s\", \"date\": \"1986-01-01\", \"country\": \"XE\", \"disambiguation\": \"\", \"artist-credit\": %s,"
			" \"media\": [{\"position\": 1, \"format\": \"CD\", \"title\": \"\", \"track-count\": %u, \"track-offset\": 0,"
			" \"tracks\": [", n, group->releases->len + 1, group->title, status, credit, n_songs);
		for (k = 0; k < n_songs + (video ? 1 : 0); k++) {
			const gchar *song = k < n_songs ? songs[k] : "A Film of the Harbour";
			const gint64 ms = k < n_songs ? lengths[k] : 1500000;

			if (k == n_songs)
				g_string_append(out, "]}, {\"position\": 2, \"format\": \"DVD-Video\", \"title\": \"\", \"track-count\": 1,"
					" \"track-offset\": 0, \"tracks\": [");
			g_string_append_printf(out, "%s{\"id\": \"d5000000-0000-4000-8000-%06u%03u%03u\", \"position\": %u, \"number\":"
				" \"%u\", \"title\": \"%s\", \"length\": %" G_GINT64_FORMAT ", \"artist-credit\": %s, \"recording\": {\"id\":"
				" \"e5000000-0000-4000-8000-%06u%06u\", \"title\": \"%s\", \"length\": %" G_GINT64_FORMAT
				", \"artist-credit\": %s}}", k > 0 && k != n_songs ? ", " : "", n, group->releases->len + 1, k + 1,
				k < n_songs ? k + 1 : 1, k < n_songs ? k + 1 : 1, song, ms, credit, n, k + 1, song, ms, credit);
		}
		g_string_append(out, "]}]");
		g_ptr_array_add(group->releases, g_strdup(out->str));
		break;
	}
	g_mutex_unlock(&self->lock);
}

void
axis_test_musicbrainz_answers_clear(AxisTestMusicBrainz *self)
{
	g_mutex_lock(&self->lock);
	g_ptr_array_set_size(self->answers, 0);
	g_mutex_unlock(&self->lock);
}
