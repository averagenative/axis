/*
 * test-download-slskd.c - the slskd download client kind and the calls of a
 * search through it, against a stand-in for slskd's API on loopback, a real
 * database and a real volume in a scratch directory
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The stand-in (tests/axis-test-slskd.c) answers as slskd's source at 0.26.2
 * says it does.  These tests show what Axis does with such answers; what a
 * real slskd answers is checked by `make check-slskd`.  Nothing here reaches
 * the Soulseek network.
 *
 * The waits of a kind that waits for a peer are cut to a hundredth (120
 * seconds to 1.2, 30 seconds to 0.3) by AxisDownloadTuning.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-library.h"
#include "axis-test-slskd.h"
#include "axis-test-storage.h"
#include "core/axis-settings.h"
#include "download/axis-download.h"
#include "download/axis-download-model.h"
#include "download/axis-download-private.h"
#include "download/axis-download-slskd.h"
#include "storage/axis-storage.h"

#define KEY        "made-up-slskd-key-7c1d9e0a5f"
#define USER       "a made+up user"
#define FOLDER     "@@share\\Music\\Made Up Artist - Made Up Album"
#define DOWNLOADS  "/app/downloads"
#define BATCHES    "/api/v0/transfers/downloads/batches"
#define POST_BATCH "POST " BATCHES
#define GET_BATCH  "GET " BATCHES "/{id}"
#define DROP       "DELETE /api/v0/transfers/downloads/{user}/{id}"

/* ── Reading answers (no database) ──────────────────────────────── */

static void
test_parse_version(void)
{
	static const struct
	{
		const gchar      *text;
		AxisSlskdVersion  is;
	} rows[] = {
		{ "0.26.0", AXIS_SLSKD_VERSION_OK }, { "0.26.1", AXIS_SLSKD_VERSION_OK }, { "0.26.2", AXIS_SLSKD_VERSION_OK },
		{ "0.26.3", AXIS_SLSKD_VERSION_NEWER }, { "0.27.0", AXIS_SLSKD_VERSION_NEWER },
		{ "0.26.2.0", AXIS_SLSKD_VERSION_OK }, { "0.26.2-rc.1", AXIS_SLSKD_VERSION_OK },
		{ "0.25.1", AXIS_SLSKD_VERSION_OLD }, { "0.25.99", AXIS_SLSKD_VERSION_OLD },
		{ "0.0.0", AXIS_SLSKD_VERSION_DEVELOPMENT }, { "1.0.0", AXIS_SLSKD_VERSION_MAJOR },
		{ "12.1.4", AXIS_SLSKD_VERSION_MAJOR }, { "", AXIS_SLSKD_VERSION_UNREADABLE },
		{ "0.26", AXIS_SLSKD_VERSION_UNREADABLE }, { "latest", AXIS_SLSKD_VERSION_UNREADABLE },
		{ "0.26.2x", AXIS_SLSKD_VERSION_UNREADABLE }, { "0.9999999999.0", AXIS_SLSKD_VERSION_UNREADABLE },
		{ NULL, AXIS_SLSKD_VERSION_UNREADABLE }
	};
	g_autofree gchar *json = axis_slskd_parse_version("\"0.26.2\"", 8);
	g_autofree gchar *plain = axis_slskd_parse_version("0.26.0\n", 7);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		if (axis_slskd_version_check(rows[i].text) != rows[i].is)
			g_error("%s is not %d", rows[i].text, rows[i].is);
	}
	g_assert_cmpstr(json, ==, "0.26.2");
	g_assert_cmpstr(plain, ==, "0.26.0");
	g_assert_null(axis_slskd_parse_version("<html>", 6));
	g_assert_null(axis_slskd_parse_version("\"a b\"", 5));
	g_assert_cmpint(axis_slskd_parse_enabled("true", 4), ==, 1);
	g_assert_cmpint(axis_slskd_parse_enabled("false", 5), ==, 0);
	g_assert_cmpint(axis_slskd_parse_enabled("\"true\"", 6), ==, -1);
}

static void
test_parse_names(void)
{
	static const gchar *const users[] = { "x", "a made+up user", "M\303\244dchen", "[clan]name", "..." };
	static const gchar *const no_users[] = { "", " x", "x ", "a/b", "a\\b", "50%", "why?", "a#b", "a\nb", "a\303", ".", "..",
		"a\342\200\256b", "a\302\205b" };
	static const gchar *const names[] = { "a\\b\\c.mp3", "@@x\\01 - A.flac", "a/b.mp3", "only.mp3", "a\\..b\\c" };
	static const gchar *const no_names[] = { "", "a\\\\b", "\\a", "a\\", "a\\..\\b", "a\\.\\b", "..", "a/../b", "a\\b/c",
		"a\\b\001", "a\\b\nc", "a\\\342\200\256b", "a\\\303" };
	g_autofree gchar *long_user = g_strnfill(101, 'u');
	g_autofree gchar *long_part = g_strnfill(201, 'p');
	g_autofree gchar *parts = g_strnfill(1025, 'a');
	guint i;

	for (i = 0; i < G_N_ELEMENTS(users); i++)
		g_assert_true(axis_slskd_user_valid(users[i]));
	for (i = 0; i < G_N_ELEMENTS(no_users); i++)
		g_assert_false(axis_slskd_user_valid(no_users[i]));
	for (i = 0; i < G_N_ELEMENTS(names); i++)
		g_assert_true(axis_slskd_name_valid(names[i]));
	for (i = 0; i < G_N_ELEMENTS(no_names); i++)
		g_assert_false(axis_slskd_name_valid(no_names[i]));
	g_assert_false(axis_slskd_user_valid(long_user));
	g_assert_true(axis_slskd_user_valid(long_user + 1));
	g_assert_false(axis_slskd_name_valid(long_part));
	g_assert_true(axis_slskd_name_valid(long_part + 1));
	for (i = 100; i < 1025; i += 100)
		parts[i] = '\\';
	g_assert_false(axis_slskd_name_valid(parts));
	g_assert_true(axis_slskd_name_valid(parts + 1));
}

static void
test_states(void)
{
	static const struct
	{
		const gchar            *words;
		AxisSlskdTransferState  is;
	} rows[] = {
		{ "None", AXIS_SLSKD_TRANSFER_UNKNOWN }, { "Requested", AXIS_SLSKD_TRANSFER_QUEUED_HERE },
		{ "Queued", AXIS_SLSKD_TRANSFER_QUEUED_HERE }, { "Queued, Locally", AXIS_SLSKD_TRANSFER_QUEUED_HERE },
		{ "Queued, Remotely", AXIS_SLSKD_TRANSFER_QUEUED_THERE },
		{ "Remotely,Queued", AXIS_SLSKD_TRANSFER_QUEUED_THERE },
		{ "Initializing", AXIS_SLSKD_TRANSFER_MOVING }, { "InProgress", AXIS_SLSKD_TRANSFER_MOVING },
		{ "Completed, Succeeded", AXIS_SLSKD_TRANSFER_SUCCEEDED },
		{ "Succeeded ,  Completed", AXIS_SLSKD_TRANSFER_SUCCEEDED },
		{ "Completed, Cancelled", AXIS_SLSKD_TRANSFER_CANCELLED },
		{ "Completed, TimedOut", AXIS_SLSKD_TRANSFER_TIMED_OUT },
		{ "Completed, Errored", AXIS_SLSKD_TRANSFER_ERRORED },
		{ "Completed, Rejected", AXIS_SLSKD_TRANSFER_REJECTED },
		{ "Completed, Aborted", AXIS_SLSKD_TRANSFER_ABORTED },
		{ "Completed", AXIS_SLSKD_TRANSFER_UNKNOWN }, { "Succeeded", AXIS_SLSKD_TRANSFER_UNKNOWN },
		{ "CompletedSucceeded", AXIS_SLSKD_TRANSFER_UNKNOWN }, { "", AXIS_SLSKD_TRANSFER_UNKNOWN },
		{ NULL, AXIS_SLSKD_TRANSFER_UNKNOWN }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		if (axis_slskd_transfer_state(rows[i].words) != rows[i].is)
			g_error("\"%s\" is read as %d", rows[i].words, axis_slskd_transfer_state(rows[i].words));
	}
	g_assert_false(axis_slskd_transfer_ended(AXIS_SLSKD_TRANSFER_UNKNOWN));
	g_assert_false(axis_slskd_transfer_ended(AXIS_SLSKD_TRANSFER_MOVING));
	g_assert_true(axis_slskd_transfer_ended(AXIS_SLSKD_TRANSFER_SUCCEEDED));
	g_assert_true(axis_slskd_transfer_ended(AXIS_SLSKD_TRANSFER_ABORTED));
}

/* Each bound of each answer. */
static void
test_answer_bounds(void)
{
	GString *text = g_string_new("[");
	g_autoptr(AxisSlskdAnswers) answers = NULL;
	g_autoptr(GPtrArray) listing = NULL;
	guint i;
	guint k;

	/* 260 peers of one file; one whose name fails; one of 2,001 files. */
	for (i = 0; i < 260; i++)
		g_string_append_printf(text, "{\"username\":\"u%u\",\"files\":[{\"filename\":\"a\\\\b%u.mp3\",\"size\":5}]},", i, i);
	g_string_append(text, "{\"username\":\"bad/name\",\"files\":[]},{\"username\":\"much\",\"files\":[");
	for (k = 0; k < 2001; k++)
		g_string_append_printf(text, "%s{\"filename\":\"a\\\\%u.mp3\"}", k > 0 ? "," : "", k);
	g_string_append(text, "]}]");
	answers = axis_slskd_parse_answers(text->str, text->len);
	g_assert_nonnull(answers);
	g_assert_cmpuint(answers->responses, ==, 262);
	g_assert_cmpuint(answers->peers->len, ==, AXIS_SLSKD_MAX_PEERS);
	g_assert_cmpuint(answers->n_left_out, ==, 12);
	g_clear_pointer(&answers, axis_slskd_answers_free);

	/* A peer of 2,000 files is read, and 10,000 files in all. */
	g_string_assign(text, "[");
	for (i = 0; i < 6; i++) {
		g_string_append_printf(text, "%s{\"username\":\"u%u\",\"files\":[", i > 0 ? "," : "", i);
		for (k = 0; k < 2000; k++)
			g_string_append_printf(text, "%s{\"filename\":\"a\\\\%u.mp3\"}", k > 0 ? "," : "", k);
		g_string_append(text, "]}");
	}
	g_string_append_c(text, ']');
	answers = axis_slskd_parse_answers(text->str, text->len);
	g_assert_nonnull(answers);
	g_assert_cmpuint(answers->peers->len, ==, 5);
	g_assert_cmpuint(answers->n_files, ==, AXIS_SLSKD_MAX_FILES);
	g_assert_cmpuint(answers->n_left_out, ==, 1);
	g_clear_pointer(&answers, axis_slskd_answers_free);

	/* The claims, a name that fails and a locked file. */
	g_string_assign(text, "[{\"username\":\"u\",\"hasFreeUploadSlot\":true,\"queueLength\":7,\"uploadSpeed\":900,\"files\":["
		"{\"filename\":\"a\\\\1.mp3\",\"size\":9,\"bitRate\":320,\"length\":61,\"isVariableBitRate\":false},"
		"{\"filename\":\"a\\\\..\\\\2.mp3\",\"size\":-4,\"bitRate\":\"fast\"}],"
		"\"lockedFiles\":[{\"filename\":\"a\\\\3.mp3\"}]}]");
	answers = axis_slskd_parse_answers(text->str, text->len);
	g_assert_nonnull(answers);
	{
		const AxisSlskdPeer *peer = g_ptr_array_index(answers->peers, 0);
		const AxisSlskdFile *file = g_ptr_array_index(peer->files, 0);

		g_assert_true(peer->free_slot);
		g_assert_cmpint(peer->queue_length, ==, 7);
		g_assert_cmpint(peer->speed, ==, 900);
		g_assert_cmpuint(peer->files->len, ==, 3);
		g_assert_cmpstr(file->name, ==, "a\\1.mp3");
		g_assert_cmpint(file->bit_rate, ==, 320);
		g_assert_cmpint(file->length_s, ==, 61);
		g_assert_cmpint(file->variable, ==, 0);
		file = g_ptr_array_index(peer->files, 1);
		g_assert_null(file->name);
		g_assert_cmpint(file->size, ==, 0);
		g_assert_cmpint(file->bit_rate, ==, 0);
		g_assert_cmpint(file->variable, ==, -1);
		file = g_ptr_array_index(peer->files, 2);
		g_assert_true(file->locked);
	}

	/* A listing: its files' names are joined to the folder's; too many, none. */
	g_string_assign(text, "[{\"name\":\"a\\\\b\",\"files\":[{\"filename\":\"1.mp3\",\"size\":3},{\"filename\":\"x\\\\2.mp3\"}]}]");
	listing = axis_slskd_parse_listing(text->str, text->len);
	g_assert_nonnull(listing);
	{
		const AxisSlskdListing *folder = g_ptr_array_index(listing, 0);

		g_assert_cmpstr(folder->folder, ==, "a\\b");
		g_assert_cmpstr(((const AxisSlskdFile *)g_ptr_array_index(folder->files, 0))->name, ==, "a\\b\\1.mp3");
		g_assert_null(((const AxisSlskdFile *)g_ptr_array_index(folder->files, 1))->name);
	}
	g_string_assign(text, "[{\"name\":\"a\",\"files\":[");
	for (k = 0; k <= AXIS_SLSKD_MAX_LISTING_FILES; k++)
		g_string_append_printf(text, "%s{\"filename\":\"%u.mp3\"}", k > 0 ? "," : "", k);
	g_string_append(text, "]}]");
	g_assert_null(axis_slskd_parse_listing(text->str, text->len));
	{
		g_autofree gchar *blank = g_strnfill(AXIS_SLSKD_MAX_LISTING_BYTES + 1, ' ');

		blank[0] = '[';
		blank[AXIS_SLSKD_MAX_LISTING_BYTES] = ']';
		g_assert_null(axis_slskd_parse_listing(blank, AXIS_SLSKD_MAX_LISTING_BYTES + 1));
	}

	/* Anything else is nothing. */
	g_assert_null(axis_slskd_parse_answers("{}", 2));
	g_assert_null(axis_slskd_parse_answers("", 0));
	g_assert_null(axis_slskd_parse_answers("[{", 2));
	g_assert_null(axis_slskd_parse_search("{}", 2));
	g_assert_null(axis_slskd_parse_batch("{\"id\":\"x\"}", 10));
	g_assert_null(axis_slskd_parse_state("{\"version\":{}}", 14));
	g_assert_null(axis_slskd_parse_files("[]", 2));
	g_string_free(text, TRUE);
}

/* ── A description ──────────────────────────────────────────────── */

static gchar *
uuid(guint n)
{
	return g_strdup_printf("%08x-1111-4222-8333-444444444444", n);
}

/* A release of @discs disc folders (0: one folder, with no disc), each of
 * @files files; its batches' ids begin with @first. */
static GBytes *
describe(
	const gchar *user,
	guint        first,
	guint        discs,
	guint        files
){
	GString *text = g_string_new(NULL);
	guint d;
	guint f;

	g_string_append_printf(text, "{\"v\":1,\"user\":\"%s\",\"folder\":\"@@share\\\\Music\\\\Made Up Artist - Made Up Album\","
		"\"parts\":[", user);
	for (d = 0; d < MAX(discs, 1); d++) {
		g_autofree gchar *id = uuid(first + d);

		g_string_append_printf(text, "%s{\"disc\":%u,\"batch\":\"%s\",\"files\":[", d > 0 ? "," : "", discs > 0 ? d + 1 : 0,
			id);
		for (f = 0; f < files; f++)
			g_string_append_printf(text, "%s{\"name\":\"@@share\\\\Music\\\\Made Up Artist - Made Up Album\\\\%u%02u - Song.mp3\","
				"\"size\":%u,\"track\":%u}", f > 0 ? "," : "", d + 1, f + 1, 100 + f, f + 1);
		g_string_append(text, "]}");
	}
	g_string_append(text, "]}");
	return g_string_free_to_bytes(text);
}

static void
assert_no_description(const gchar *text)
{
	g_autofree gchar *problem = NULL;

	if (axis_slskd_description_parse(text, strlen(text), &problem) != NULL)
		g_error("taken: %s", text);
	g_assert_nonnull(problem);
}

static void
test_description(void)
{
	static const gchar id[] = "00000001-1111-4222-8333-444444444444";
	g_autoptr(GBytes) bytes = describe("u", 1, 6, 3);
	g_autoptr(AxisSlskdDescription) read = axis_slskd_description_parse(g_bytes_get_data(bytes, NULL),
		g_bytes_get_size(bytes), NULL);
	g_autofree gchar *ref = NULL;
	AxisSlskdRefPart parts[AXIS_SLSKD_MAX_PARTS];
	g_autoptr(GBytes) seven = describe("u", 1, 7, 1);
	g_autoptr(GBytes) many = describe("u", 1, 0, 201);
	g_autofree gchar *seven_text = g_strndup(g_bytes_get_data(seven, NULL), g_bytes_get_size(seven));
	g_autofree gchar *many_text = g_strndup(g_bytes_get_data(many, NULL), g_bytes_get_size(many));
	g_autofree gchar *twice = g_strdup_printf("{\"v\":1,\"user\":\"u\",\"folder\":\"a\",\"parts\":[{\"disc\":0,\"batch\":\"%s\","
		"\"files\":[{\"name\":\"a\\\\1.mp3\",\"size\":1},{\"name\":\"a\\\\1.mp3\",\"size\":1}]}]}", id);
	g_autofree gchar *dots = g_strdup_printf("{\"v\":1,\"user\":\"u\",\"folder\":\"a\",\"parts\":[{\"disc\":0,\"batch\":\"%s\","
		"\"files\":[{\"name\":\"a\\\\..\\\\1.mp3\",\"size\":1}]}]}", id);
	g_autofree gchar *empty = g_strdup_printf("{\"v\":1,\"user\":\"u\",\"folder\":\"a\",\"parts\":[{\"disc\":0,\"batch\":\"%s\","
		"\"files\":[{\"name\":\"a\\\\1.mp3\",\"size\":0}]}]}", id);
	g_autofree gchar *discs = g_strdup_printf("{\"v\":1,\"user\":\"u\",\"folder\":\"a\",\"parts\":[{\"disc\":1,\"batch\":\"%s\","
		"\"files\":[{\"name\":\"a\\\\1.mp3\",\"size\":1}]},{\"disc\":1,\"batch\":\"00000002-1111-4222-8333-444444444444\","
		"\"files\":[{\"name\":\"a\\\\2.mp3\",\"size\":1}]}]}", id);
	guint i;

	g_assert_nonnull(read);
	g_assert_cmpuint(read->parts->len, ==, 6);
	ref = axis_slskd_description_ref(read);
	g_assert_true(axis_download_ref_valid(ref));
	g_assert_cmpuint(axis_slskd_ref_parse(ref, parts), ==, 6);
	g_assert_cmpstr(parts[0].batch, ==, id);
	g_assert_cmpuint(parts[5].files, ==, 3);
	g_assert_cmpuint(axis_slskd_ref_parse("x", parts), ==, 0);
	g_assert_cmpuint(axis_slskd_ref_parse("00000001-1111-4222-8333-444444444444", parts), ==, 0);
	g_assert_cmpuint(axis_slskd_ref_parse("00000001-1111-4222-8333-444444444444:0", parts), ==, 0);
	g_assert_cmpuint(axis_slskd_ref_parse("00000001-1111-4222-8333-444444444444:3+", parts), ==, 0);
	assert_no_description("");
	assert_no_description("[]");
	assert_no_description("{\"v\":2}");
	assert_no_description("{\"v\":1,\"user\":\"a/b\",\"folder\":\"a\",\"parts\":[]}");
	assert_no_description("{\"v\":1,\"user\":\"a\",\"folder\":\"a\",\"parts\":[]}");
	assert_no_description(seven_text);
	assert_no_description(many_text);
	assert_no_description(twice);
	assert_no_description(dots);
	assert_no_description(empty);
	assert_no_description(discs);
	/* A file of 2 GiB is the largest. */
	for (i = 0; i < 2; i++) {
		g_autofree gchar *large = g_strdup_printf("{\"v\":1,\"user\":\"u\",\"folder\":\"a\",\"parts\":[{\"disc\":0,\"batch\":"
			"\"%s\",\"files\":[{\"name\":\"a\\\\1.mp3\",\"size\":%" G_GINT64_FORMAT "}]}]}", id,
			G_GINT64_CONSTANT(2147483648) + i);
		g_autoptr(AxisSlskdDescription) taken = i == 0 ? axis_slskd_description_parse(large, strlen(large), NULL) : NULL;

		if (i == 0)
			g_assert_nonnull(taken);
		else
			assert_no_description(large);
	}
}

/* A peer's own words are not slskd's restart: that is another state, and its
 * words and no more. */
static void
test_restart_words(void)
{
	static const struct
	{
		const gchar *state;
		const gchar *why;
		gboolean     restarted;
	} rows[] = {
		{ "Completed, Errored", "Application shut down", TRUE },
		{ "Completed, Rejected", "Transfer rejected: Application shut down", FALSE },
		{ "Completed, Rejected", "Application shut down", FALSE },
		{ "Completed, Errored", "Transfer failed: Application shut down", FALSE },
		{ "Completed, Cancelled", "Application shut down", FALSE }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *text = g_strdup_printf("{\"id\":\"00000001-1111-4222-8333-444444444444\",\"username\":\"made up\","
			"\"transfers\":[{\"id\":\"00000002-1111-4222-8333-444444444444\",\"state\":\"%s\",\"size\":9,\"exception\":\"%s\"}]}",
			rows[i].state, rows[i].why);
		g_autoptr(AxisSlskdBatch) batch = axis_slskd_parse_batch(text, strlen(text));

		g_assert_nonnull(batch);
		g_assert_cmpint(((const AxisSlskdTransfer *)g_ptr_array_index(batch->transfers, 0))->restarted, ==,
			rows[i].restarted);
	}
}

/* The bound of one peer by itself, with room left for its files and for it. */
static void
test_peer_bound(void)
{
	GString *text = g_string_new("[{\"username\":\"much\",\"files\":[");
	g_autoptr(AxisSlskdAnswers) answers = NULL;
	guint k;

	for (k = 0; k < 2001; k++)
		g_string_append_printf(text, "%s{\"filename\":\"a\\\\%u.mp3\"}", k > 0 ? "," : "", k);
	g_string_append(text, "]}]");
	answers = axis_slskd_parse_answers(text->str, text->len);
	g_string_free(text, TRUE);
	g_assert_nonnull(answers);
	g_assert_cmpuint(answers->peers->len, ==, 0);
	g_assert_cmpuint(answers->n_left_out, ==, 1);
}

/* 400 transfers of a batch are read, and one of more is said to be cut. */
static void
test_batch_bound(void)
{
	guint n;
	guint k;

	for (n = 400; n <= 401; n++) {
		GString *text = g_string_new("{\"id\":\"00000001-1111-4222-8333-444444444444\",\"username\":\"u\",\"transfers\":[");
		g_autoptr(AxisSlskdBatch) batch = NULL;

		for (k = 0; k < n; k++)
			g_string_append_printf(text, "%s{\"state\":\"InProgress\",\"size\":9}", k > 0 ? "," : "");
		g_string_append(text, "]}");
		batch = axis_slskd_parse_batch(text->str, text->len);
		g_string_free(text, TRUE);
		g_assert_nonnull(batch);
		g_assert_cmpuint(batch->transfers->len, ==, 400);
		g_assert_cmpint(batch->cut, ==, n > 400);
	}
}

/* ── The fixture ────────────────────────────────────────────────── */

typedef struct
{
	AxisTestLibrary *t;
	AxisTestSlskd   *slskd;
	AxisDownloads   *downloads;
	gchar           *disk;
	gchar           *folder;	/* slskd's downloads folder, on the disk */
	gint64           volume_id;
	gint64           client_id;
} Fixture;

static AxisDownloads *
layer_new(Fixture *fx)
{
	AxisDownloads *downloads = axis_downloads_new(fx->t->pool, fx->t->storage, NULL);
	AxisDownloadTuning tuning;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_add_kind(downloads, axis_download_slskd_kind(), &error));
	g_assert_no_error(error);
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 1500;
	tuning.peer_waits_percent = 1;
	axis_downloads_set_tuning(downloads, &tuning);
	return downloads;
}

static gint64
add_client(
	Fixture     *fx,
	const gchar *name,
	const gchar *base_path,
	const gchar *key
){
	AxisDownloadClientSpec spec;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	memset(&spec, 0, sizeof(spec));
	spec.name = name;
	spec.kind = AXIS_DOWNLOAD_SLSKD_NAME;
	spec.address = fx->slskd->base;
	spec.base_path = base_path;
	spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	spec.enabled = TRUE;
	spec.secret = key;
	spec.downloads_folder = DOWNLOADS;
	g_assert_true(axis_downloads_save_client(fx->downloads, 0, &spec, &id, &error));
	g_assert_no_error(error);
	g_assert_true(axis_downloads_add_path_map(fx->downloads, id, DOWNLOADS, fx->volume_id, "slskd", &error));
	g_assert_no_error(error);
	return id;
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_download_slskd_forget();
	fx->t = axis_test_library_new(4);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->folder = g_build_filename(fx->disk, "slskd", NULL);
	axis_test_storage_mkdir(fx->folder);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	fx->slskd = axis_test_slskd_new(KEY, fx->folder);
	fx->downloads = layer_new(fx);
	fx->client_id = add_client(fx, "Made up slskd", NULL, KEY);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (fx->t == NULL)
		return;
	axis_downloads_unref(fx->downloads);
	axis_test_slskd_free(fx->slskd);
	g_free(fx->disk);
	g_free(fx->folder);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
	axis_download_slskd_forget();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	return axis_test_db_query(fx->t->db, sql);
}

static void
assert_state(
	Fixture     *fx,
	gint64       id,
	const gchar *expected
){
	g_autofree gchar *now = q(fx, "SELECT state || coalesce(' ' || problem, '') || coalesce(' ' || message, '')"
		" FROM download WHERE id = %" G_GINT64_FORMAT, id);

	if (!g_str_has_prefix(now, expected))
		g_error("download %" G_GINT64_FORMAT " is %s, not %s", id, now, expected);
}

/* Sends @release; the error's code, or -1. */
static gint
send(
	Fixture *fx,
	GBytes  *release,
	gint64  *id
){
	AxisDownloadRequest request;
	g_autoptr(GError) error = NULL;

	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_SOULSEEK;
	request.file = release;
	request.release_name = USER ":Made Up Artist - Made Up Album";
	request.module = "music";
	*id = 0;
	if (axis_downloads_add(fx->downloads, &request, id, &error))
		return -1;
	g_assert_cmpuint(error->domain, ==, AXIS_DOWNLOAD_ERROR);
	g_assert_null(strstr(error->message, KEY));
	g_test_message("not sent: %s", error->message);
	return error->code;
}

static gint64
sent(
	Fixture *fx,
	guint    first,
	guint    discs,
	guint    files
){
	g_autoptr(GBytes) release = describe(USER, first, discs, files);
	gint64 id = 0;

	g_assert_cmpint(send(fx, release, &id), ==, -1);
	assert_state(fx, id, "queued");
	return id;
}

static AxisDownloadPollReport
poll(Fixture *fx)
{
	AxisDownloadPollReport report;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_poll_client(fx->downloads, fx->client_id, NULL, &report, &error));
	g_assert_no_error(error);
	return report;
}

/* The client's test: -1, or the error that its stored state stands for; @note (nullable). */
static gint
try_client(
	Fixture  *fx,
	gint64    id,
	gchar   **note
){
	AxisDownloadTestResult result;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *state = NULL;
	gint code = -1;

	g_assert_true(axis_downloads_test_client(fx->downloads, id, &result, &error));
	g_assert_no_error(error);
	state = q(fx, "SELECT state FROM download_client WHERE id = %" G_GINT64_FORMAT, id);
	if (strcmp(state, "refused") == 0)
		code = g_str_has_prefix(result.note, AXIS_DOWNLOAD_SETUP_FAULT ": ") ? AXIS_DOWNLOAD_ERROR_SETUP :
			AXIS_DOWNLOAD_ERROR_AUTH;
	else if (strcmp(state, "ok") != 0)
		code = AXIS_DOWNLOAD_ERROR_FAILED;
	g_assert_true(result.note == NULL || strstr(result.note, KEY) == NULL);
	if (note != NULL)
		*note = g_strdup(result.note);
	axis_download_test_result_clear(&result);
	return code;
}

static void
assert_has(
	const gchar *text,
	const gchar *part
){
	if (text == NULL || strstr(text, part) == NULL)
		g_error("\"%s\" is not in \"%s\"", part, text);
}

static guint
n_removed(Fixture *fx)
{
	guint n = 0;
	guint i;

	for (i = 0; i < fx->slskd->transfers->len; i++)
		n += axis_test_slskd_transfer(fx->slskd, i)->removed ? 1 : 0;
	return n;
}

/* Every file of a folder of the disk, as a count. */
static guint
n_entries(const gchar *path)
{
	g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);
	guint n = 0;

	while (dir != NULL && g_dir_read_name(dir) != NULL)
		n++;
	return n;
}

/* ── The client ─────────────────────────────────────────────────── */

/* The whole of a download's life, and a search's, with the key in its header
 * alone: in no address, no body, no log line and no row. */
static void
test_key_in_header_only(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *transcript = NULL;
	g_autofree gchar *rows = NULL;
	g_autofree gchar *header = g_strdup_printf("X-API-Key: %s", KEY);
	g_auto(GStrv) parts = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id;
	guint i;
	guint sent_keys = 0;

	(void)data;
	g_assert_cmpint(try_client(fx, fx->client_id, NULL), ==, -1);
	id = sent(fx, 1, 0, 2);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	poll(fx);
	assert_state(fx, id, "completed");
	g_assert_true(axis_downloads_remove(fx->downloads, id, TRUE, &error));
	g_assert_no_error(error);

	transcript = axis_test_plex_transcript(fx->slskd->server);
	parts = g_strsplit(transcript, KEY, -1);
	for (i = 0; parts[i + 1] != NULL; i++) {
		g_autofree gchar *tail = g_ascii_strdown(parts[i], -1);

		g_assert_true(g_str_has_suffix(tail, "x-api-key: "));
		sent_keys++;
	}
	g_assert_cmpuint(sent_keys, ==, fx->slskd->calls->len - axis_test_slskd_count(fx->slskd, "GET /api/v0/session/enabled"));
	g_assert_cmpuint(axis_test_log_count((GLogLevelFlags)G_LOG_LEVEL_MASK, "*" KEY "*"), ==, 0);
	rows = q(fx, "SELECT count(*) FROM (SELECT to_jsonb(d)::text AS t FROM download d UNION ALL"
		" SELECT to_jsonb(c)::text FROM download_client c UNION ALL SELECT to_jsonb(j)::text FROM job j) x"
		" WHERE t LIKE '%%%s%%'", KEY);
	g_assert_cmpstr(rows, ==, "0");
}

/* Every method and path that Axis asks is in the design's table. */
static void
test_endpoints(Fixture *fx, gconstpointer data)
{
	static const gchar *const table[] = {
		"GET /api/v0/session/enabled", "GET /api/v0/application/version", "GET /api/v0/application",
		"POST /api/v0/searches", "GET /api/v0/searches/{id}", "PUT /api/v0/searches/{id}",
		"GET /api/v0/searches/{id}/responses", "DELETE /api/v0/searches/{id}", "POST /api/v0/users/{user}/directory",
		POST_BATCH, GET_BATCH, DROP, "GET /api/v0/files/downloads/directories/{folder}"
	};
	g_autofree gchar *search = uuid(77);
	g_autoptr(AxisSlskdSearch) read = NULL;
	g_autoptr(AxisSlskdAnswers) answers = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autoptr(GError) error = NULL;
	AxisSlskdAnswer answer;
	gint64 id;
	guint i;
	guint k;

	(void)data;
	g_assert_cmpint(try_client(fx, fx->client_id, NULL), ==, -1);
	g_assert_true(axis_slskd_search_start(fx->downloads, fx->client_id, NULL, search, "made up", &answer, &error));
	g_assert_true(axis_slskd_search_read(fx->downloads, fx->client_id, NULL, search, &answer, &read, &error));
	g_assert_true(axis_slskd_search_cancel(fx->downloads, fx->client_id, NULL, search, &answer, &error));
	g_assert_true(axis_slskd_search_answers(fx->downloads, fx->client_id, NULL, search, &answer, &answers, &error));
	g_assert_true(axis_slskd_search_delete(fx->downloads, fx->client_id, NULL, search, &answer, &error));
	g_assert_true(axis_slskd_folder_list(fx->downloads, fx->client_id, NULL, USER, FOLDER, &answer, &folders, &error));
	g_assert_no_error(error);
	id = sent(fx, 1, 2, 2);
	poll(fx);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	poll(fx);
	g_assert_true(axis_downloads_remove(fx->downloads, id, TRUE, &error));
	g_assert_no_error(error);
	for (i = 0; i < fx->slskd->calls->len; i++) {
		const gchar *call = g_ptr_array_index(fx->slskd->calls, i);

		for (k = 0; k < G_N_ELEMENTS(table) && strcmp(table[k], call) != 0; k++)
			;
		if (k == G_N_ELEMENTS(table))
			g_error("%s is not a call of the table", call);
	}
	for (k = 0; k < G_N_ELEMENTS(table); k++)
		g_assert_cmpuint(axis_test_slskd_count(fx->slskd, table[k]), >, 0);
	g_assert_cmpuint(fx->slskd->unknown, ==, 0);
	g_assert_cmpuint(fx->slskd->without_key, ==, 0);
}

static void
test_test_version(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *version;
		gint         code;
		const gchar *says;
	} rows[] = {
		{ "\"0.26.0\"", -1, "Logged in to Soulseek. slskd shares 41 files in 3 folders." },
		{ "0.26.2", -1, "Logged in" },
		{ "\"0.27.1\"", -1, "newer than the versions of slskd that Axis was checked with (up to 0.26.2)" },
		{ "\"0.25.1\"", AXIS_DOWNLOAD_ERROR_SETUP, "Axis needs slskd 0.26.0 or later, for its batches; this slskd is 0.25.1" },
		{ "\"0.0.0\"", AXIS_DOWNLOAD_ERROR_SETUP, "a development build of slskd" },
		{ "\"1.0.0\"", AXIS_DOWNLOAD_ERROR_SETUP, "before 1.0.0 only" },
		{ "\"<b>x</b>\"", AXIS_DOWNLOAD_ERROR_SETUP, "cannot read the version" }
	};
	guint i;

	(void)data;
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *note = NULL;

		axis_test_slskd_set(&fx->slskd->version, rows[i].version);
		g_assert_cmpint(try_client(fx, fx->client_id, &note), ==, rows[i].code);
		assert_has(note, rows[i].says);
	}
}

static void
test_test_not_logged_in(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *note = NULL;
	g_autofree gchar *state = NULL;

	(void)data;
	fx->slskd->logged_in = FALSE;
	g_assert_cmpint(try_client(fx, fx->client_id, &note), ==, -1);
	assert_has(note, "Working, not logged in to Soulseek.");
	state = q(fx, "SELECT state FROM download_client WHERE id = %" G_GINT64_FORMAT, fx->client_id);
	g_assert_cmpstr(state, ==, "ok");
}

static void
test_test_key_refused(Fixture *fx, gconstpointer data)
{
	gint64 other = add_client(fx, "Another", NULL, "a-wrong-made-up-key");

	(void)data;
	g_assert_cmpint(try_client(fx, other, NULL), ==, AXIS_DOWNLOAD_ERROR_AUTH);
	/* (Asked with no key first, then once with it.) */
	g_assert_cmpuint(fx->slskd->without_key, ==, 1);
}

static void
test_test_auth_off(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *note = NULL;

	(void)data;
	fx->slskd->auth_off = TRUE;
	g_assert_cmpint(try_client(fx, fx->client_id, &note), ==, -1);
	assert_has(note, "slskd takes any request without a key, as an administrator's");
}

static void
test_test_relay_agent(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *note = NULL;

	(void)data;
	fx->slskd->relay_agent = TRUE;
	g_assert_cmpint(try_client(fx, fx->client_id, &note), ==, AXIS_DOWNLOAD_ERROR_SETUP);
	assert_has(note, "slskd runs as a relay agent");
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, "GET /api/v0/files*"), ==, 0);
}

/* A 403 to any call is how the client is set up, never its key refused. */
static void
test_forbidden_is_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) release = describe(USER, 1, 0, 2);
	g_autofree gchar *search = uuid(9);
	g_autoptr(AxisSlskdState) state = NULL;
	g_autoptr(GError) error = NULL;
	AxisSlskdAnswer answer;
	gint64 id;

	(void)data;
	g_assert_cmpint(try_client(fx, fx->client_id, NULL), ==, -1);
	fx->slskd->relay_agent = TRUE;
	g_assert_cmpint(send(fx, release, &id), ==, AXIS_DOWNLOAD_ERROR_SETUP);
	assert_state(fx, id, "failed");
	g_assert_false(axis_slskd_search_start(fx->downloads, fx->client_id, NULL, search, "made up", &answer, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_SETUP);
	g_clear_error(&error);
	fx->slskd->fail_state = 403;
	g_assert_false(axis_slskd_get_state(fx->downloads, fx->client_id, NULL, &state, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_SETUP);
}

static void
test_test_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *note = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *own = g_build_filename(fx->folder, AXIS_DOWNLOAD_SLSKD_CATEGORY, NULL);
	g_autofree gchar *elsewhere = g_build_filename(fx->disk, "elsewhere", NULL);
	g_autoptr(GBytes) release = describe(USER, 1, 0, 1);
	g_autoptr(GError) error = NULL;
	gint64 id;

	(void)data;
	/* Seen; Axis's folder is there now, and its file is not. */
	g_assert_cmpint(try_client(fx, fx->client_id, NULL), ==, -1);
	g_assert_true(g_file_test(own, G_FILE_TEST_IS_DIR));
	g_assert_cmpuint(n_entries(own), ==, 0);

	/* The mapping leads to another folder. */
	axis_test_storage_mkdir(elsewhere);
	axis_test_slskd_set(&fx->slskd->downloads, elsewhere);
	g_assert_cmpint(try_client(fx, fx->client_id, &note), ==, AXIS_DOWNLOAD_ERROR_SETUP);
	assert_has(note, "the path mapping does not lead to slskd's downloads folder");
	assert_has(note, "slskd/" AXIS_DOWNLOAD_SLSKD_CATEGORY);
	g_assert_cmpuint(n_entries(own), ==, 0);

	/* Looked at before the first fetch of this process, and when a mapping
	 * changed; then no more. */
	axis_downloads_unref(fx->downloads);
	fx->downloads = layer_new(fx);
	g_assert_cmpint(send(fx, release, &id), ==, AXIS_DOWNLOAD_ERROR_SETUP);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, 0);
	axis_test_slskd_set(&fx->slskd->downloads, fx->folder);
	sent(fx, 10, 0, 1);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	axis_test_slskd_forget_calls(fx->slskd);
	sent(fx, 11, 0, 1);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, "GET /api/v0/files*"), ==, 0);
	g_assert_true(axis_downloads_add_path_map(fx->downloads, fx->client_id, "/app/other", fx->volume_id, "other", &error));
	g_assert_no_error(error);
	sent(fx, 12, 0, 1);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, "GET /api/v0/files*"), ==, 1);

	/* Nothing may be written. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_cmpint(try_client(fx, fx->client_id, &again), ==, AXIS_DOWNLOAD_ERROR_SETUP);
	assert_has(again, "Axis cannot write in");
}

static void
test_base_path(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id;

	(void)data;
	axis_test_slskd_set(&fx->slskd->prefix, "/soul/seek");
	g_assert_true(axis_downloads_delete_client(fx->downloads, fx->client_id, &error));
	fx->client_id = add_client(fx, "Under a path", "/soul/seek", KEY);
	g_assert_cmpint(try_client(fx, fx->client_id, NULL), ==, -1);
	id = sent(fx, 1, 0, 2);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	poll(fx);
	assert_state(fx, id, "completed");
	g_assert_true(axis_downloads_remove(fx->downloads, id, TRUE, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(fx->slskd->unknown, ==, 0);
}

/* A client of this kind is not saved without its downloads folder; one of
 * another kind has none.  Its category is its own unless one is typed. */
static void
test_client_saved(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = { NULL, "", "downloads", "/", "/app/../x", "/app/\001" };
	g_autofree gchar *row = q(fx, "SELECT category || ' ' || downloads_folder FROM download_client");
	g_autofree gchar *after = NULL;
	AxisDownloadClientSpec spec;
	g_autoptr(GError) error = NULL;
	guint i;

	(void)data;
	g_assert_cmpstr(row, ==, AXIS_DOWNLOAD_SLSKD_CATEGORY " " DOWNLOADS);
	memset(&spec, 0, sizeof(spec));
	spec.name = "Another";
	spec.kind = AXIS_DOWNLOAD_SLSKD_NAME;
	spec.address = fx->slskd->base;
	spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		spec.downloads_folder = bad[i];
		g_assert_false(axis_downloads_save_client(fx->downloads, 0, &spec, NULL, &error));
		g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
		g_clear_error(&error);
	}
	/* An edit with none keeps it. */
	spec.downloads_folder = NULL;
	g_assert_true(axis_downloads_save_client(fx->downloads, fx->client_id, &spec, NULL, &error));
	g_assert_no_error(error);
	after = q(fx, "SELECT name || ' ' || downloads_folder FROM download_client");
	g_assert_cmpstr(after, ==, "Another " DOWNLOADS);
}

/* ── The calls of a search ──────────────────────────────────────── */

static void
test_state_fields(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisSlskdState) state = NULL;
	g_autoptr(AxisSlskdState) bare = axis_slskd_parse_state("{\"server\":{}}", 13);
	g_autofree gchar *account = NULL;
	g_autoptr(GError) error = NULL;

	(void)data;
	fx->slskd->logged_in = FALSE;
	fx->slskd->connecting = TRUE;
	fx->slskd->watchdog_trying = TRUE;
	fx->slskd->watchdog_vpn = TRUE;
	axis_test_slskd_set(&fx->slskd->next_attempt, "2026-03-03T12:01:30.5Z");
	g_assert_true(axis_slskd_get_state(fx->downloads, fx->client_id, NULL, &state, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(state->version, ==, "0.26.2");
	g_assert_cmpstr(state->server, ==, "Connecting");
	g_assert_false(state->connected);
	g_assert_false(state->logged_in);
	g_assert_true(state->connecting);
	g_assert_false(state->logging_in);
	g_assert_true(state->watchdog_enabled);
	g_assert_true(state->watchdog_attempting);
	g_assert_true(state->watchdog_vpn);
	g_assert_cmpint(state->next_attempt_us, ==, G_GINT64_CONSTANT(1772539290500000));
	g_assert_cmpint(state->shared_folders, ==, 3);
	g_assert_cmpint(state->shared_files, ==, 41);

	/* Absent ones. */
	g_assert_nonnull(bare);
	g_assert_null(bare->version);
	g_assert_null(bare->server);
	g_assert_false(bare->logged_in);
	g_assert_false(bare->watchdog_enabled);
	g_assert_cmpint(bare->next_attempt_us, ==, 0);
	g_assert_cmpint(bare->shared_files, ==, -1);

	/* The account's name has a call of its own. */
	g_assert_true(axis_slskd_get_account(fx->downloads, fx->client_id, NULL, &account, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(account, ==, AXIS_TEST_SLSKD_ACCOUNT);
	g_assert_cmpuint(axis_test_log_count((GLogLevelFlags)G_LOG_LEVEL_MASK, "*" AXIS_TEST_SLSKD_ACCOUNT "*"), ==, 0);
	g_assert_cmpuint(axis_test_log_count((GLogLevelFlags)G_LOG_LEVEL_MASK, "*" AXIS_TEST_SLSKD_VPN "*"), ==, 0);
}

static void
test_search_calls(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *id = uuid(5);
	g_autofree gchar *other = uuid(6);
	g_autofree gchar *expected = NULL;
	g_autofree gchar *long_query = g_strnfill(201, 'q');
	g_autoptr(AxisSlskdSearch) search = NULL;
	g_autoptr(AxisSlskdAnswers) answers = NULL;
	g_autoptr(GError) error = NULL;
	AxisSlskdAnswer answer;

	(void)data;
	axis_test_slskd_set(&fx->slskd->search_answers, "[{\"username\":\"u\",\"files\":[{\"filename\":\"a\\\\1.mp3\",\"size\":5}]}]");
	fx->slskd->search_responses = 1;

	/* What is sent is what the design says. */
	g_assert_true(axis_slskd_search_start(fx->downloads, fx->client_id, NULL, id, "made up words", &answer, &error));
	g_assert_no_error(error);
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_OK);
	expected = g_strdup_printf("{\"id\":\"%s\",\"searchText\":\"made up words\",\"searchTimeout\":15000,\"responseLimit\":250,"
		"\"fileLimit\":10000,\"filterResponses\":true,\"minimumResponseFileCount\":1,\"maximumPeerQueueLength\":1000000,"
		"\"minimumPeerUploadSpeed\":0}", id);
	g_assert_cmpstr(axis_test_slskd_last_body(fx->slskd, "POST /api/v0/searches"), ==, expected);

	g_assert_true(axis_slskd_search_read(fx->downloads, fx->client_id, NULL, id, &answer, &search, &error));
	g_assert_false(search->complete);
	g_clear_pointer(&search, axis_slskd_search_free);
	g_assert_true(axis_slskd_search_read(fx->downloads, fx->client_id, NULL, id, &answer, &search, &error));
	g_assert_true(search->complete);
	g_assert_true(search->timed_out);
	g_assert_cmpint(search->responses, ==, 1);
	g_assert_true(axis_slskd_search_answers(fx->downloads, fx->client_id, NULL, id, &answer, &answers, &error));
	g_assert_cmpuint(answers->peers->len, ==, 1);
	g_assert_true(axis_slskd_search_delete(fx->downloads, fx->client_id, NULL, id, &answer, &error));
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_OK);
	g_assert_true(axis_slskd_search_delete(fx->downloads, fx->client_id, NULL, id, &answer, &error));
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_ABSENT);
	g_clear_pointer(&search, axis_slskd_search_free);
	g_assert_true(axis_slskd_search_read(fx->downloads, fx->client_id, NULL, id, &answer, &search, &error));
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_ABSENT);
	g_assert_null(search);

	/* Cancelled. */
	fx->slskd->search_polls = -1;
	g_assert_true(axis_slskd_search_start(fx->downloads, fx->client_id, NULL, other, "made up", &answer, &error));
	g_assert_true(axis_slskd_search_cancel(fx->downloads, fx->client_id, NULL, other, &answer, &error));
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_OK);
	g_assert_true(axis_slskd_search_read(fx->downloads, fx->client_id, NULL, other, &answer, &search, &error));
	g_assert_true(search->complete);
	g_assert_true(search->cancelled);

	/* slskd's own answers, and no answer. */
	g_assert_true(axis_slskd_search_start(fx->downloads, fx->client_id, NULL, other, "made up", &answer, &error));
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_REFUSED);
	fx->slskd->search_busy = 1;
	g_assert_true(axis_slskd_search_start(fx->downloads, fx->client_id, NULL, id, "made up", &answer, &error));
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_BUSY);
	fx->slskd->logged_in = FALSE;
	g_assert_true(axis_slskd_search_start(fx->downloads, fx->client_id, NULL, id, "made up", &answer, &error));
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_NOT_READY);
	fx->slskd->search_status = 500;
	g_assert_false(axis_slskd_search_start(fx->downloads, fx->client_id, NULL, id, "made up", &answer, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_FAILED);
	g_clear_error(&error);

	/* What Axis never sends. */
	axis_test_slskd_forget_calls(fx->slskd);
	g_assert_false(axis_slskd_search_start(fx->downloads, fx->client_id, NULL, id, long_query, &answer, &error));
	g_clear_error(&error);
	g_assert_false(axis_slskd_search_start(fx->downloads, fx->client_id, NULL, id, "", &answer, &error));
	g_clear_error(&error);
	g_assert_false(axis_slskd_search_delete(fx->downloads, fx->client_id, NULL, "../application", &answer, &error));
	g_clear_error(&error);
	g_assert_cmpuint(fx->slskd->calls->len, ==, 0);
}

static void
test_listing_answers(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) folders = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *transcript = NULL;
	AxisSlskdAnswer answer;
	gint64 before;

	(void)data;
#define LIST() axis_slskd_folder_list(fx->downloads, fx->client_id, NULL, USER, FOLDER, &answer, &folders, &error)
	axis_test_slskd_set(&fx->slskd->folder_answer, "[{\"name\":\"a\\\\b\",\"fileCount\":1,\"files\":[{\"filename\":\"1.mp3\","
		"\"size\":5}]}]");
	g_assert_true(LIST());
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_OK);
	g_assert_cmpuint(folders->len, ==, 1);
	g_clear_pointer(&folders, g_ptr_array_unref);
	transcript = axis_test_plex_transcript(fx->slskd->server);
	assert_has(transcript, "/api/v0/users/" USER "/directory");
	g_assert_cmpstr(axis_test_slskd_last_body(fx->slskd, "POST /api/v0/users*"), ==,
		"{\"directory\":\"@@share\\\\Music\\\\Made Up Artist - Made Up Album\"}");

	axis_test_slskd_set(&fx->slskd->folder_answer, NULL);
	g_assert_true(LIST());
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_ABSENT);
	fx->slskd->folder_status = 500;
	g_assert_true(LIST());
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_NOT_REACHED);
	/* Its own limit: 60 seconds, a hundredth of it here. */
	g_assert_cmpint(AXIS_SLSKD_LISTING_LIMIT_MS, ==, 60000);
	fx->slskd->folder_status = G_MAXUINT;
	before = g_get_monotonic_time();
	g_assert_true(LIST());
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_NOT_REACHED);
	g_assert_cmpint(g_get_monotonic_time() - before, >=, 550 * 1000);
	g_assert_cmpint(g_get_monotonic_time() - before, <, 1400 * 1000);
	fx->slskd->folder_status = 0;
	axis_test_slskd_set(&fx->slskd->folder_answer, "{}");
	g_assert_false(LIST());
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREADABLE);
#undef LIST
}

/* ── Sending ────────────────────────────────────────────────────── */

static void
test_batch_sent_once(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *expected = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *first = uuid(1);
	gint64 id;

	(void)data;
	id = sent(fx, 1, 0, 2);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, 1);
	expected = g_strdup_printf("{\"id\":\"%s\",\"username\":\"" USER "\",\"files\":["
		"{\"filename\":\"@@share\\\\Music\\\\Made Up Artist - Made Up Album\\\\101 - Song.mp3\",\"size\":100},"
		"{\"filename\":\"@@share\\\\Music\\\\Made Up Artist - Made Up Album\\\\102 - Song.mp3\",\"size\":101}],"
		"\"options\":{\"destination\":\"" AXIS_DOWNLOAD_SLSKD_CATEGORY "/%s\"}}", first, first);
	g_assert_cmpstr(axis_test_slskd_last_body(fx->slskd, POST_BATCH), ==, expected);
	ref = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	{
		g_autofree gchar *known = g_strdup_printf("%s:2", first);

		g_assert_cmpstr(ref, ==, known);
	}
	poll(fx);
	assert_state(fx, id, "queued");
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, 1);

	/* A description out of shape: nothing is recorded or sent. */
	{
		g_autoptr(GBytes) bad = g_bytes_new_static("{\"v\":1}", 7);
		g_autofree gchar *n = NULL;
		gint64 none;

		g_assert_cmpint(send(fx, bad, &none), ==, AXIS_DOWNLOAD_ERROR_INVALID);
		n = q(fx, "SELECT count(*) FROM download");
		g_assert_cmpstr(n, ==, "1");
	}
}

/* Each answer to a batch: what it means, and that nothing of a release that
 * failed is left at slskd. */
static void
test_batch_answers(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		guint        status;
		gint         make;
		const gchar *message;
		gint         code;
		const gchar *says;
		guint        posts;
	} rows[] = {
		{ 201, -1, NULL, -1, "queued", 1 },
		{ 207, 1, "odd words", AXIS_DOWNLOAD_ERROR_UNDONE, "failed Not sent: slskd did not queue 2 of the 3 files: odd words", 1 },
		{ 200, 0, "odd words", AXIS_DOWNLOAD_ERROR_UNDONE, "failed Not sent: slskd did not queue 3 of the 3 files", 1 },
		{ 400, -2, "\"Two or more " KEY " files\"", AXIS_DOWNLOAD_ERROR_REFUSED, "failed Not sent: slskd refused Axis's request for it: ", 1 },
		{ 404, -2, NULL, AXIS_DOWNLOAD_ERROR_PEER, "failed Not sent: the person who shares it is offline", 1 },
		{ 500, -2, NULL, AXIS_DOWNLOAD_ERROR_PEER, "failed Not sent: the person who shares it could not be reached", 1 },
		{ 401, -2, NULL, AXIS_DOWNLOAD_ERROR_AUTH, "failed", 1 },
		{ 403, -2, NULL, AXIS_DOWNLOAD_ERROR_SETUP, "failed", 1 }
	};
	guint i;
	gint64 id;

	(void)data;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*refused Axis's request for a folder*");
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autoptr(GBytes) release = describe(USER, 100 + i, 0, 3);
		guint before = fx->slskd->transfers->len;
		guint t;

		axis_test_slskd_forget_calls(fx->slskd);
		axis_test_slskd_plan(fx->slskd, rows[i].status, rows[i].make, rows[i].message);
		g_assert_cmpint(send(fx, release, &id), ==, rows[i].code);
		assert_state(fx, id, rows[i].says);
		g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, rows[i].posts);
		for (t = before; t < fx->slskd->transfers->len; t++)
			g_assert_true(rows[i].code == -1 || axis_test_slskd_transfer(fx->slskd, t)->removed);
		if (rows[i].code == -1)
			axis_test_slskd_succeed_all(fx->slskd, TRUE);
	}
	g_assert_cmpuint(axis_test_log_count((GLogLevelFlags)G_LOG_LEVEL_MASK, "*" KEY "*"), ==, 0);
	{
		g_autofree gchar *shown = q(fx, "SELECT count(*) FROM download WHERE problem LIKE '%%" KEY "%%'");

		g_assert_cmpstr(shown, ==, "0");
	}

	/* 409: an earlier try made it: read by its id, and gone on with. */
	{
		g_autoptr(GBytes) release = describe(USER, 200, 0, 3);

		axis_test_slskd_plan(fx->slskd, 409, -1, NULL);
		g_assert_cmpint(send(fx, release, &id), ==, -1);
		assert_state(fx, id, "queued");
	}

	/* 429: twice waited for, then it is over. */
	{
		g_autoptr(GBytes) release = describe(USER, 210, 0, 3);
		g_autoptr(GBytes) another = describe("another", 220, 0, 3);
		gint64 before = g_get_monotonic_time();

		axis_test_slskd_forget_calls(fx->slskd);
		for (i = 0; i < 2; i++)
			axis_test_slskd_plan(fx->slskd, 429, -2, NULL);
		g_assert_cmpint(send(fx, another, &id), ==, -1);
		g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, 3);
		g_assert_cmpint(g_get_monotonic_time() - before, >=, 600 * 1000);
		for (i = 0; i < 3; i++)
			axis_test_slskd_plan(fx->slskd, 429, -2, NULL);
		g_assert_cmpint(send(fx, release, &id), ==, AXIS_DOWNLOAD_ERROR_BUSY);
		assert_state(fx, id, "failed Not sent: slskd is busy");
		g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, 6);
	}

	/* Not logged in: a 500, and no batch. */
	{
		g_autoptr(GBytes) release = describe(USER, 230, 0, 3);

		fx->slskd->logged_in = FALSE;
		g_assert_cmpint(send(fx, release, &id), ==, AXIS_DOWNLOAD_ERROR_UNDONE);
		assert_state(fx, id, "failed Not sent: slskd is not logged in to Soulseek");
	}
}

static void
test_batch_deadline(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) whole = describe(USER, 1, 0, 2);
	g_autoptr(GBytes) none = describe(USER, 2, 0, 3);
	gint64 before;
	gint64 id;

	(void)data;
	g_assert_cmpint(try_client(fx, fx->client_id, NULL), ==, -1);
	g_assert_cmpint(AXIS_SLSKD_BATCH_LIMIT_MS, ==, 120000);
	/* No answer within the time limit; slskd made it: followed. */
	axis_test_slskd_plan(fx->slskd, 0, -1, NULL);
	before = g_get_monotonic_time();
	g_assert_cmpint(send(fx, whole, &id), ==, -1);
	g_assert_cmpint(g_get_monotonic_time() - before, >=, 1150 * 1000);
	assert_state(fx, id, "queued");
	/* It made none. */
	axis_test_slskd_plan(fx->slskd, 0, -2, NULL);
	g_assert_cmpint(send(fx, none, &id), ==, AXIS_DOWNLOAD_ERROR_PEER);
	assert_state(fx, id, "failed");
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, 2);
}

static void
test_batch_after_500(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) release = describe(USER, 1, 0, 2);
	gint64 id;

	(void)data;
	axis_test_slskd_plan(fx->slskd, 500, -1, NULL);
	g_assert_cmpint(send(fx, release, &id), ==, -1);
	assert_state(fx, id, "queued");
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, 1);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	poll(fx);
	assert_state(fx, id, "completed");
}

static void
test_batch_empty(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) release = describe(USER, 1, 0, 2);
	g_autoptr(GBytes) again = describe(USER, 2, 0, 2);
	g_autofree gchar *row = NULL;
	gint64 id;

	(void)data;
	axis_test_slskd_plan(fx->slskd, 500, 0, NULL);
	g_assert_cmpint(send(fx, release, &id), ==, AXIS_DOWNLOAD_ERROR_PEER);
	assert_state(fx, id, "failed");
	/* One that slskd has with no transfer is never complete, whoever asks. */
	axis_test_slskd_plan(fx->slskd, 201, -1, NULL);
	g_assert_cmpint(send(fx, again, &id), ==, -1);
	g_ptr_array_set_size(fx->slskd->transfers, 0);
	poll(fx);
	row = q(fx, "SELECT state || ' ' || (completed_at IS NULL)::text FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(row, ==, "failed true");
}

static void
test_batch_short(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) release = describe(USER, 1, 0, 3);
	gint64 id;

	(void)data;
	axis_test_slskd_plan(fx->slskd, 500, 2, NULL);
	g_assert_cmpint(send(fx, release, &id), ==, AXIS_DOWNLOAD_ERROR_UNDONE);
	assert_state(fx, id, "failed Not sent: slskd queued 2 of the 3 files only, and they were taken back");
	g_assert_cmpuint(fx->slskd->transfers->len, ==, 2);
	g_assert_cmpuint(n_removed(fx), ==, 2);

	/* A later disc's: the earlier disc's go too. */
	{
		g_autoptr(GBytes) discs = describe("another", 10, 3, 2);

		axis_test_slskd_plan(fx->slskd, 201, -1, NULL);
		axis_test_slskd_plan(fx->slskd, 404, -2, NULL);
		g_assert_cmpint(send(fx, discs, &id), ==, AXIS_DOWNLOAD_ERROR_PEER);
		g_assert_cmpuint(fx->slskd->transfers->len, ==, 4);
		g_assert_cmpuint(n_removed(fx), ==, 4);
	}

	/* slskd does not say that it let go: not known, and settled later. */
	{
		g_autoptr(GBytes) stuck = describe("a third", 20, 0, 3);

		fx->slskd->cancel_reads = 1000;
		axis_test_slskd_plan(fx->slskd, 500, 2, NULL);
		g_assert_cmpint(send(fx, stuck, &id), ==, AXIS_DOWNLOAD_ERROR_UNCERTAIN);
		assert_state(fx, id, "sending");
	}
}

/* slskd makes a batch after its download was taken as never sent: it goes, and
 * what came of it, when it is looked for; for a day, once an hour. */
static void
test_batch_made_late(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) release = describe(USER, 1, 0, 2);
	g_autofree gchar *first = uuid(1);
	g_autofree gchar *folder = g_build_filename(fx->folder, AXIS_DOWNLOAD_SLSKD_CATEGORY, first, NULL);
	g_autoptr(GError) error = NULL;
	AxisHttpSession *none = NULL;
	gint64 id;
	guint reads;
	guint drops;

	(void)data;
	(void)none;
	axis_test_slskd_plan(fx->slskd, 0, -2, NULL);
	g_assert_cmpint(send(fx, release, &id), ==, AXIS_DOWNLOAD_ERROR_PEER);
	poll(fx);
	reads = axis_test_slskd_count(fx->slskd, GET_BATCH);
	poll(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, GET_BATCH), ==, reads);

	/* slskd makes it now, and a file of it comes. */
	{
		AxisTestSlskdBatch *batch = g_new0(AxisTestSlskdBatch, 1);
		AxisTestSlskdTransfer *one;
		AxisTestSlskdTransfer *two;

		batch->id = g_strdup(first);
		batch->user = g_strdup(USER);
		batch->destination = g_strdup_printf(AXIS_DOWNLOAD_SLSKD_CATEGORY "/%s", first);
		g_ptr_array_add(fx->slskd->batches, batch);
		one = axis_test_slskd_add_persons(fx->slskd, USER, "a\\1.mp3", "Queued, Remotely");
		two = axis_test_slskd_add_persons(fx->slskd, USER, "a\\2.mp3", "Queued, Remotely");
		one->batch = g_strdup(first);
		two->batch = g_strdup(first);
		axis_test_slskd_succeed(fx->slskd, one, TRUE);
	}
	g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
	poll(fx);
	g_assert_cmpuint(n_removed(fx), ==, 0);
	g_assert_cmpint(AXIS_SLSKD_LATE_LOOK_S, ==, 3600);
	/* An hour later slskd does not let go of it: the next look is an hour
	 * after that one. */
	fx->slskd->cancel_reads = 1000;
	axis_download_slskd_forget();
	poll(fx);
	drops = axis_test_slskd_count(fx->slskd, DROP);
	g_assert_cmpuint(drops, >, 0);
	poll(fx);
	poll(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, drops);
	/* A look that slskd refused the key for, or did not answer, was none. */
	axis_test_slskd_transfer(fx->slskd, 1)->cancelling = 1;
	axis_download_slskd_forget();
	fx->slskd->batch_status = 401;
	reads = axis_test_slskd_count(fx->slskd, GET_BATCH);
	{
		AxisDownloadPollReport report;

		(void)axis_downloads_poll_client(fx->downloads, fx->client_id, NULL, &report, NULL);
	}
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, GET_BATCH), ==, reads + 1);
	fx->slskd->batch_status = 0;
	poll(fx);
	g_assert_cmpuint(n_removed(fx), ==, 2);
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	assert_state(fx, id, "failed");

	/* After a day it is not looked for. */
	axis_test_db_exec(fx->t->db, "UPDATE download SET finished_at = now() - interval '25 hours'");
	axis_download_slskd_forget();
	reads = axis_test_slskd_count(fx->slskd, GET_BATCH);
	poll(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, GET_BATCH), ==, reads);
}

/* Cancels the layer a little later. */
static gpointer
stop_soon(gpointer data)
{
	g_usleep(150 * 1000);
	axis_downloads_stop(data);
	return NULL;
}

static gpointer
send_three_discs(gpointer data)
{
	Fixture *fx = data;
	gint64 id;

	id = sent(fx, 40, 3, 2);
	g_assert_cmpint(id, >, 0);
	return NULL;
}

/* A poll of the client does not wait for the half minute between two discs. */
static void
test_gap_lets_go(Fixture *fx, gconstpointer data)
{
	GThread *thread = g_thread_new("discs", send_three_discs, fx);

	(void)data;
	while (axis_test_slskd_count(fx->slskd, POST_BATCH) == 0)
		g_usleep(2000);
	g_usleep(20 * 1000);
	(void)poll(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, 1);
	g_thread_join(thread);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, 3);
}

static gboolean
goes_on_once(
	gpointer   data,
	gchar    **why
){
	guint *asked = data;

	*why = (*asked)++ == 0 ? NULL : g_strdup("it is of a test");
	return *why == NULL;
}

/* A sender that no longer wants it ends it between two discs: what was sent is
 * taken back. */
static void
test_go_on_asked(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) release = describe(USER, 50, 3, 2);
	g_autoptr(GError) error = NULL;
	AxisDownloadRequest request;
	guint asked = 0;
	guint i;

	(void)data;
	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_SOULSEEK;
	request.file = release;
	request.release_name = USER ":Made Up Artist - Made Up Album";
	request.module = "music";
	request.go_on = goes_on_once;
	request.go_on_data = &asked;
	g_assert_false(axis_downloads_add(fx->downloads, &request, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNDONE);
	g_assert_nonnull(strstr(error->message, "it is of a test"));
	g_assert_cmpuint(asked, ==, 2);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, 2);
	for (i = 0; i < fx->slskd->transfers->len; i++)
		g_assert_true(axis_test_slskd_transfer(fx->slskd, i)->removed ||
			g_str_has_prefix(axis_test_slskd_transfer(fx->slskd, i)->state, "Completed, Cancelled") ||
			axis_test_slskd_transfer(fx->slskd, i)->cancelling > 0);
}

/* Nor is a batch that slskd was too busy for posted again, and then nothing was
 * asked of anyone. */
static void
test_go_on_after_busy(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) release = describe(USER, 50, 0, 3);
	g_autoptr(GBytes) discs = describe(USER, 60, 2, 2);
	AxisDownloadRequest request;
	guint i;

	(void)data;
	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_SOULSEEK;
	request.release_name = USER ":Made Up Artist - Made Up Album";
	request.module = "music";
	request.go_on = goes_on_once;
	for (i = 0; i < 2; i++) {
		g_autoptr(GError) error = NULL;
		gint code = i == 0 ? AXIS_DOWNLOAD_ERROR_BUSY : AXIS_DOWNLOAD_ERROR_UNDONE;
		guint asked = i == 0 ? 1 : 0;

		axis_test_slskd_forget_calls(fx->slskd);
		request.file = i == 0 ? release : discs;
		request.go_on_data = &asked;
		axis_test_slskd_plan(fx->slskd, i == 0 ? 429 : 201, i == 0 ? -2 : -1, NULL);
		if (i == 1)
			axis_test_slskd_plan(fx->slskd, 429, -2, NULL);
		g_assert_false(axis_downloads_add(fx->downloads, &request, NULL, &error));
		/* (With a first disc at slskd it is not as if nothing was.) */
		g_assert_error(error, AXIS_DOWNLOAD_ERROR, code);
		g_assert_nonnull(strstr(error->message, "it is of a test"));
		g_assert_cmpuint(asked, ==, 2);
		g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, i == 0 ? 1u : 2u);
	}
}

static void
test_batches_apart(Fixture *fx, gconstpointer data)
{
	g_autoptr(GArray) times = NULL;
	g_autoptr(GPtrArray) requests = NULL;
	gint64 last = 0;
	guint posts = 0;
	guint i;
	gint64 id;

	(void)data;
	g_assert_cmpint(AXIS_SLSKD_BATCH_GAP_MS, ==, 30000);
	id = sent(fx, 1, 3, 2);
	times = axis_test_plex_request_times(fx->slskd->server);
	requests = axis_test_plex_requests(fx->slskd->server);
	for (i = 0; i < requests->len; i++) {
		gint64 at = g_array_index(times, gint64, i);

		if (strstr(g_ptr_array_index(requests, i), POST_BATCH) != g_ptr_array_index(requests, i))
			continue;
		if (posts++ > 0)
			g_assert_cmpint(at - last, >=, 299 * 1000);
		last = at;
	}
	g_assert_cmpuint(posts, ==, 3);
	for (i = 0; i < 3; i++) {
		const AxisTestSlskdBatch *batch = g_ptr_array_index(fx->slskd->batches, i);
		g_autofree gchar *first = uuid(1);
		g_autofree gchar *expected = g_strdup_printf(AXIS_DOWNLOAD_SLSKD_CATEGORY "/%s/CD%u", first, i + 1);

		g_assert_cmpstr(batch->destination, ==, expected);
	}
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	poll(fx);
	assert_state(fx, id, "completed");

	/* The login cannot be seen between two discs: what was sent is not known. */
	{
		g_autoptr(GBytes) release = describe("another", 10, 2, 2);
		guint before = axis_test_slskd_count(fx->slskd, POST_BATCH);

		fx->slskd->fail_state = 500;
		g_assert_cmpint(send(fx, release, &id), ==, AXIS_DOWNLOAD_ERROR_UNCERTAIN);
		fx->slskd->fail_state = 0;
		assert_state(fx, id, "sending");
		g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, before + 1);
	}

	/* The login is lost between two discs: no other is sent, and the first is
	 * taken back. */
	{
		g_autoptr(GBytes) release = describe("a fourth", 30, 2, 2);
		guint before = axis_test_slskd_count(fx->slskd, POST_BATCH);

		fx->slskd->logout_after = 1;
		g_assert_cmpint(send(fx, release, &id), ==, AXIS_DOWNLOAD_ERROR_UNDONE);
		fx->slskd->logged_in = TRUE;
		assert_state(fx, id, "failed");
		g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, before + 1);
		for (i = 0; i < fx->slskd->transfers->len; i++) {
			const AxisTestSlskdTransfer *transfer = axis_test_slskd_transfer(fx->slskd, i);

			g_assert_true(transfer->removed || strcmp(transfer->user, "a fourth") != 0);
		}
	}

	/* A stop of Axis does not wait for the gap. */
	{
		g_autoptr(GBytes) release = describe("a third", 20, 2, 2);
		AxisDownloadTuning tuning = { 1500, 20 };
		GThread *thread;
		gint64 before;

		axis_downloads_set_tuning(fx->downloads, &tuning);	/* 6 seconds */
		thread = g_thread_new("stop", stop_soon, fx->downloads);
		before = g_get_monotonic_time();
		g_assert_cmpint(send(fx, release, &id), ==, AXIS_DOWNLOAD_ERROR_UNCERTAIN);
		g_assert_cmpint(g_get_monotonic_time() - before, <, 3 * G_USEC_PER_SEC);
		g_thread_join(thread);
		assert_state(fx, id, "sending");
	}
}

/* Left while it was sent: nothing is said of it for ten minutes from the
 * later of its record and Axis's start; then it is whole, or not at all. */
static void
test_reconcile_after(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) whole = describe(USER, 1, 2, 2);
	g_autoptr(GBytes) part = describe("another", 10, 2, 2);
	g_autoptr(GBytes) none = describe("a third", 20, 0, 2);
	AxisDownloadPollReport report;
	gint64 ids[3];

	(void)data;
	g_assert_cmpint(AXIS_SLSKD_RECONCILE_S, ==, 600);
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_AFTER_SEND);
	send(fx, whole, &ids[0]);
	send(fx, part, &ids[1]);
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_AFTER_RECORD);
	send(fx, none, &ids[2]);
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_NONE);
	/* The second disc of one was never sent. */
	g_ptr_array_remove_index(fx->slskd->batches, 3);

	axis_test_slskd_forget_calls(fx->slskd);
	report = poll(fx);
	g_assert_cmpuint(report.adopted + report.not_found + report.held, ==, 0);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, GET_BATCH), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE download SET created_at = now() - interval '11 minutes'");
	poll(fx);
	assert_state(fx, ids[0], "sending");	/* Axis started just now */
	fx->downloads->started_us -= (gint64)11 * 60 * G_USEC_PER_SEC;
	report = poll(fx);
	g_assert_cmpuint(report.adopted, ==, 1);
	g_assert_cmpuint(report.not_found, ==, 2);
	assert_state(fx, ids[0], "queued");
	assert_state(fx, ids[1], "failed");
	assert_state(fx, ids[2], "failed");
	g_assert_false(axis_test_slskd_transfer(fx->slskd, 0)->removed);
	g_assert_true(axis_test_slskd_transfer(fx->slskd, 4)->removed);
	g_assert_true(axis_test_slskd_transfer(fx->slskd, 5)->removed);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, POST_BATCH), ==, 0);
}

static void
test_batch_in_progress(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) release = describe(USER, 1, 0, 2);
	AxisTestSlskdTransfer *theirs = axis_test_slskd_add_persons(fx->slskd, USER, FOLDER "\\101 - Song.mp3", "InProgress");
	AxisTestSlskdTransfer *other = axis_test_slskd_add_persons(fx->slskd, USER, FOLDER "\\102 - Song.mp3", "InProgress");
	gint64 id;

	(void)data;
	g_assert_cmpint(send(fx, release, &id), ==, AXIS_DOWNLOAD_ERROR_EXISTS);
	assert_state(fx, id, "failed Not sent: slskd is fetching the same files from that person already");
	g_assert_false(theirs->removed);
	g_assert_cmpuint(theirs->cancelling, ==, 0);
	g_assert_cmpstr(other->state, ==, "InProgress");
}

/* ── Following ──────────────────────────────────────────────────── */

static void
test_following(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *state;
		const gchar *exception;
		const gchar *is;
	} rows[] = {
		{ "Queued, Locally", NULL, "queued" },
		{ "Queued, Remotely", NULL, "queued" },
		{ "Requested", NULL, "queued" },
		{ "Initializing", NULL, "downloading" },
		{ "InProgress", NULL, "downloading" },
		{ "Shelved", NULL, "downloading" },	/* unknown: as it was */
		{ "Completed, Rejected", "Transfer rejected: Too many files", "failed" },
		{ "Completed, Cancelled", NULL, "failed" },
		{ "Completed, TimedOut", NULL, "failed" },
		{ "Completed, Errored", "made up " KEY, "failed" },
		{ "Completed, Aborted", NULL, "failed" }
	};
	gint64 id = 0;
	guint i;

	(void)data;
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		AxisTestSlskdTransfer *transfer;

		if (i == 0 || i > 6)
			id = sent(fx, 10 + i, 0, 2);
		transfer = axis_test_slskd_transfer(fx->slskd, fx->slskd->transfers->len - 1);
		transfer->done = 50;
		axis_test_slskd_move(fx->slskd, transfer, rows[i].state, rows[i].exception);
		poll(fx);
		assert_state(fx, id, rows[i].is);
		axis_test_slskd_move(fx->slskd, axis_test_slskd_transfer(fx->slskd, fx->slskd->transfers->len - 2),
			i >= 6 ? "Completed, Cancelled" : "Queued, Remotely", NULL);
	}
	{
		g_autofree gchar *key = q(fx, "SELECT count(*) FROM download d WHERE to_jsonb(d)::text LIKE '%%" KEY "%%'");
		g_autofree gchar *said = q(fx, "SELECT count(*) FROM download WHERE message LIKE '%%Too many files%%'");

		g_assert_cmpstr(key, ==, "0");
		g_assert_cmpstr(said, ==, "1");
	}
}

static void
test_succeeded_not_moved(Fixture *fx, gconstpointer data)
{
	gint64 id = sent(fx, 1, 0, 2);
	AxisTestSlskdTransfer *last;

	(void)data;
	axis_test_slskd_succeed(fx->slskd, axis_test_slskd_transfer(fx->slskd, 0), TRUE);
	axis_test_slskd_succeed(fx->slskd, axis_test_slskd_transfer(fx->slskd, 1), FALSE);
	poll(fx);
	assert_state(fx, id, "downloading slskd has every file and has not put them into Axis's folder yet");
	/* A file of another size is not it. */
	last = axis_test_slskd_transfer(fx->slskd, 1);
	last->size++;
	axis_test_slskd_succeed(fx->slskd, last, TRUE);
	last->size--;
	poll(fx);
	assert_state(fx, id, "downloading");
	axis_test_slskd_succeed(fx->slskd, last, TRUE);
	poll(fx);
	assert_state(fx, id, "completed");

	/* Not there an hour later. */
	id = sent(fx, 2, 0, 1);
	last = axis_test_slskd_transfer(fx->slskd, 2);
	axis_test_slskd_succeed(fx->slskd, last, FALSE);
	last->ended_s -= 3000;
	poll(fx);
	assert_state(fx, id, "downloading");
	last->ended_s -= 700;
	poll(fx);
	assert_state(fx, id, "failed");
}

/* A person's transfers, of no batch, with the same user: never read, cancelled,
 * removed, counted or listed. */
static void
test_own_batches_only(Fixture *fx, gconstpointer data)
{
	AxisTestSlskdTransfer *theirs = axis_test_slskd_add_persons(fx->slskd, USER, "a\\theirs.mp3", "InProgress");
	AxisTestSlskdTransfer *done = axis_test_slskd_add_persons(fx->slskd, USER, "a\\done.mp3", "Completed, Succeeded");
	g_autoptr(GPtrArray) items = NULL;
	g_autoptr(GError) error = NULL;
	guint unreadable = 0;
	gint64 id = sent(fx, 1, 0, 2);
	AxisDownloadPollReport report = poll(fx);

	(void)data;
	g_assert_cmpuint(report.listed, ==, 1);
	g_assert_cmpuint(report.ignored, ==, 0);
	g_assert_true(axis_downloads_client_items(fx->downloads, fx->client_id, &items, &unreadable, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(items->len, ==, 1);
	g_assert_true(axis_downloads_remove(fx->downloads, id, TRUE, &error));
	g_assert_no_error(error);
	g_assert_false(theirs->removed);
	g_assert_cmpstr(theirs->state, ==, "InProgress");
	g_assert_cmpuint(theirs->cancelling, ==, 0);
	g_assert_false(done->removed);
	g_assert_cmpuint(fx->slskd->unknown, ==, 0);
}

/* Asked with no category the list says it is a part; asked with Axis's it is
 * whole, so that one slskd does not have is gone, and one never sent fails. */
static void
test_list_partial(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) items = NULL;
	g_autoptr(GBytes) release = describe(USER, 2, 0, 1);
	g_autoptr(GError) error = NULL;
	AxisDownloadPollReport report;
	g_autofree gchar *why = NULL;
	guint unreadable = 0;
	gint64 id = sent(fx, 1, 0, 1);
	gint64 sending;
	guint i;

	(void)data;
	g_assert_true(axis_downloads_client_items_full(fx->downloads, fx->client_id, &items, &unreadable, &why, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(items->len, ==, 1);
	g_assert_cmpuint(unreadable, >, 0);
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_AFTER_RECORD);
	send(fx, release, &sending);
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_NONE);
	axis_test_db_exec(fx->t->db, "UPDATE download SET created_at = now() - interval '11 minutes'");
	fx->downloads->started_us -= (gint64)11 * 60 * G_USEC_PER_SEC;
	g_ptr_array_set_size(fx->slskd->batches, 0);
	for (i = 0; i < 3; i++) {
		report = poll(fx);
		g_assert_false(report.partial);
	}
	assert_state(fx, sending, "failed");
	assert_state(fx, id, "gone");

	/* One answer that cannot be read keeps that one as it was. */
	g_ptr_array_set_size(fx->slskd->transfers, 0);
	id = sent(fx, 3, 0, 1);
	fx->slskd->batch_status = 500;
	for (i = 0; i < 4; i++)
		poll(fx);
	assert_state(fx, id, "queued");
}

static void
test_restart(Fixture *fx, gconstpointer data)
{
	gint64 id = sent(fx, 1, 0, 2);

	(void)data;
	poll(fx);
	axis_test_slskd_restart(fx->slskd);
	poll(fx);
	assert_state(fx, id, "failed");
	{
		g_autofree gchar *said = q(fx, "SELECT coalesce(message, '') FROM download WHERE id = %" G_GINT64_FORMAT, id);

		assert_has(said, "slskd restarted during the fetch");
	}
	g_assert_cmpuint(n_removed(fx), ==, 2);
	axis_test_slskd_login(fx->slskd);
	g_assert_cmpuint(fx->slskd->transfers->len, ==, 2);	/* it asks for nothing */
}

static void
test_restart_late(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id = sent(fx, 1, 0, 2);
	guint i;

	(void)data;
	axis_test_slskd_restart(fx->slskd);
	axis_test_slskd_login(fx->slskd);
	g_assert_cmpuint(fx->slskd->transfers->len, ==, 4);
	poll(fx);
	assert_state(fx, id, "failed");
	g_assert_true(axis_downloads_remove(fx->downloads, id, TRUE, &error));
	g_assert_no_error(error);
	for (i = 2; i < 4; i++) {
		g_assert_false(axis_test_slskd_transfer(fx->slskd, i)->removed);
		g_assert_cmpuint(axis_test_slskd_transfer(fx->slskd, i)->cancelling, ==, 0);
		g_assert_cmpstr(axis_test_slskd_transfer(fx->slskd, i)->state, ==, "Queued, Remotely");
	}
}

/* ── Removing ───────────────────────────────────────────────────── */

static void
test_remove_after_cancel(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id = sent(fx, 1, 0, 1);

	(void)data;
	fx->slskd->cancel_reads = 3;
	axis_test_slskd_forget_calls(fx->slskd);
	g_assert_true(axis_downloads_remove(fx->downloads, id, TRUE, &error));
	g_assert_no_error(error);
	assert_state(fx, id, "removed");
	g_assert_cmpstr(axis_test_slskd_transfer(fx->slskd, 0)->state, ==, "Completed, Cancelled");
	g_assert_true(axis_test_slskd_transfer(fx->slskd, 0)->removed);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), >=, 2);
	/* (The last thing read is the batch, which shows it removed.) */
	g_assert_cmpstr(g_ptr_array_index(fx->slskd->calls, fx->slskd->calls->len - 1), ==, GET_BATCH);

	/* slskd never lets go of it: the removal failed, and can be asked again. */
	id = sent(fx, 2, 0, 1);
	fx->slskd->cancel_reads = 1000;
	g_assert_false(axis_downloads_remove(fx->downloads, id, TRUE, &error));
	g_assert_nonnull(error);
	assert_state(fx, id, "queued");
}

static void
test_remove(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *first = uuid(1);
	g_autofree gchar *folder = g_build_filename(fx->folder, AXIS_DOWNLOAD_SLSKD_CATEGORY, first, NULL);
	g_autofree gchar *beside = g_build_filename(fx->folder, AXIS_DOWNLOAD_SLSKD_CATEGORY, "a-persons-own", NULL);
	g_autoptr(GError) error = NULL;
	gint64 id = sent(fx, 1, 2, 2);

	(void)data;
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	poll(fx);
	assert_state(fx, id, "completed");
	axis_test_storage_mkdir(beside);
	g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
	g_assert_true(axis_downloads_remove(fx->downloads, id, TRUE, &error));
	g_assert_no_error(error);
	assert_state(fx, id, "removed");
	g_assert_cmpuint(n_removed(fx), ==, 4);
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(beside, G_FILE_TEST_IS_DIR));

	/* slskd does not have it any more. */
	id = sent(fx, 5, 0, 1);
	g_ptr_array_set_size(fx->slskd->batches, 0);
	g_assert_false(axis_downloads_remove(fx->downloads, id, TRUE, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_GONE);
	assert_state(fx, id, "gone");
}

#define ADD(name, func) AXIS_TEST_ADD_DB_CASE("/download/slskd/" name, Fixture, NULL, func)

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/download/slskd/parse/version", test_parse_version);
	g_test_add_func("/download/slskd/parse/names", test_parse_names);
	g_test_add_func("/download/slskd/states", test_states);
	g_test_add_func("/download/slskd/answer-bounds", test_answer_bounds);
	g_test_add_func("/download/slskd/peer-bound", test_peer_bound);
	g_test_add_func("/download/slskd/batch-bound", test_batch_bound);
	g_test_add_func("/download/slskd/restart-words", test_restart_words);
	g_test_add_func("/download/slskd/description", test_description);
	ADD("key-in-header-only", test_key_in_header_only);
	ADD("endpoints", test_endpoints);
	ADD("test-version", test_test_version);
	ADD("test-not-logged-in", test_test_not_logged_in);
	ADD("test-key-refused", test_test_key_refused);
	ADD("test-auth-off", test_test_auth_off);
	ADD("test-relay-agent", test_test_relay_agent);
	ADD("forbidden-is-setup", test_forbidden_is_setup);
	ADD("test-folder", test_test_folder);
	ADD("base-path", test_base_path);
	ADD("client-saved", test_client_saved);
	ADD("state-fields", test_state_fields);
	ADD("search-calls", test_search_calls);
	ADD("listing-answers", test_listing_answers);
	ADD("batch-sent-once", test_batch_sent_once);
	ADD("batch-answers", test_batch_answers);
	ADD("batch-deadline", test_batch_deadline);
	ADD("batch-after-500", test_batch_after_500);
	ADD("batch-empty", test_batch_empty);
	ADD("batch-short", test_batch_short);
	ADD("batch-made-late", test_batch_made_late);
	ADD("batches-apart", test_batches_apart);
	ADD("gap-lets-go", test_gap_lets_go);
	ADD("go-on-asked", test_go_on_asked);
	ADD("go-on-after-busy", test_go_on_after_busy);
	ADD("reconcile-after", test_reconcile_after);
	ADD("batch-in-progress", test_batch_in_progress);
	ADD("following", test_following);
	ADD("succeeded-not-moved", test_succeeded_not_moved);
	ADD("own-batches-only", test_own_batches_only);
	ADD("list-partial", test_list_partial);
	ADD("slskd-restart", test_restart);
	ADD("slskd-restart-late", test_restart_late);
	ADD("remove-after-cancel", test_remove_after_cancel);
	ADD("remove", test_remove);
	return g_test_run();
}
