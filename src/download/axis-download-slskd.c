/*
 * axis-download-slskd.c - the slskd download client kind, and the calls of a
 * search on the Soulseek network through such a client
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "download/axis-download-slskd.h"

#include <string.h>

#include "download/axis-download-private.h"
#include "library/axis-library-name.h"

#define API      "/api/v0"
#define BATCHES  API "/transfers/downloads/batches"
#define TYPE     "application/json"

/* slskd completes a cancel on its own time: its batch is read again this many
 * times, this long apart. */
#define GONE_TRIES    10
#define GONE_WAIT_MS  1000

/* At most this many late looks are remembered. */
#define LOOKS_MAX     4096

static gboolean
fail(
	GError             **error,
	AxisDownloadError    code,
	const gchar         *message
){
	g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, (gint)code, message);
	return FALSE;
}

/* ── Requests ───────────────────────────────────────────────────── */

/* The key, in its header and nowhere else. */
static const gchar *const *
own_headers(
	AxisDownloadConn  *conn,
	const gchar      **store
){
	store[0] = "X-API-Key";
	store[1] = axis_download_conn_get_secret(conn);
	store[2] = NULL;
	return store[1] != NULL ? store : NULL;
}

static gboolean
ask(
	AxisDownloadConn  *conn,
	const gchar       *path,
	GBytes           **answer,
	GError           **error
){
	const gchar *store[3];

	return axis_download_conn_get(conn, path, own_headers(conn, store), answer, error);
}

/* Whether the last answer's status was @status (and @failure is that answer's,
 * not a silence). */
static gboolean
answered(
	AxisDownloadConn *conn,
	const GError     *failure,
	guint             status
){
	return axis_download_conn_get_last_status(conn) == status &&
		!g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_CANCELLED);
}

static gboolean
unreadable(
	GError      **error,
	const gchar  *what
){
	g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREADABLE, "slskd's answer cannot be read: %s", what);
	return FALSE;
}

/* The batch @id; *@batch is %NULL when slskd does not have it. */
static gboolean
read_batch(
	AxisDownloadConn  *conn,
	const gchar       *id,
	AxisSlskdBatch   **batch,
	GError           **error
){
	g_autofree gchar *path = g_strconcat(BATCHES "/", id, NULL);
	g_autoptr(GBytes) answer = NULL;
	g_autoptr(GError) local = NULL;
	gsize length = 0;
	const gchar *data;

	*batch = NULL;
	if (!ask(conn, path, &answer, &local)) {
		if (answered(conn, local, 404))
			return TRUE;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	data = g_bytes_get_data(answer, &length);
	*batch = axis_slskd_parse_batch(data, length);
	if (*batch == NULL || strcmp((*batch)->id, id) != 0 || (*batch)->cut) {
		g_clear_pointer(batch, axis_slskd_batch_free);
		return unreadable(error, "it is not the batch that was asked for");
	}
	return TRUE;
}

/* Asks slskd to cancel a transfer of Axis's that has not ended, or to take one
 * that has off its list: one request for both. */
static gboolean
drop_transfer(
	AxisDownloadConn         *conn,
	const gchar              *user,
	const AxisSlskdTransfer  *transfer,
	GError                  **error
){
	g_autofree gchar *name = g_uri_escape_string(user, NULL, FALSE);
	g_autofree gchar *path = g_strdup_printf(API "/transfers/downloads/%s/%s?remove=true", name, transfer->id);
	g_autoptr(GBytes) answer = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *store[3];

	if (axis_download_conn_delete(conn, path, own_headers(conn, store), &answer, &local) || answered(conn, local, 404))
		return TRUE;
	g_propagate_error(error, g_steal_pointer(&local));
	return FALSE;
}

/* What slskd has of the batches @parts is cancelled and removed from its list,
 * and the batches are read until each shows it: only that says so, since the
 * answer to a removal is the same either way, and a transfer that was
 * cancelled can be removed only once it has ended.  *@found: slskd has one of
 * them, with a transfer.  Fails when it could not be seen. */
static gboolean
take_back(
	AxisDownloadConn        *conn,
	const AxisSlskdRefPart  *parts,
	guint                    n,
	gboolean                *found,
	GError                 **error
){
	guint try;

	if (found != NULL)
		*found = FALSE;
	for (try = 0; try < GONE_TRIES; try++) {
		guint left = 0;
		guint i;

		if (try > 0 && !axis_download_conn_pause(conn, axis_download_conn_wait_ms(conn, GONE_WAIT_MS), error))
			return FALSE;
		for (i = 0; i < n; i++) {
			g_autoptr(AxisSlskdBatch) batch = NULL;
			guint t;

			if (!read_batch(conn, parts[i].batch, &batch, error))
				return FALSE;
			for (t = 0; batch != NULL && t < batch->transfers->len; t++) {
				const AxisSlskdTransfer *transfer = g_ptr_array_index(batch->transfers, t);

				if (found != NULL)
					*found = TRUE;
				if (transfer->removed)
					continue;
				left++;
				if (batch->user == NULL || transfer->id == NULL)
					return unreadable(error, "a transfer of the batch has no name to ask for it by");
				if (!drop_transfer(conn, batch->user, transfer, error))
					return FALSE;
			}
		}
		if (left == 0)
			return TRUE;
	}
	return fail(error, AXIS_DOWNLOAD_ERROR_FAILED, "slskd has not let go of every file of the download yet");
}

static gboolean
read_state(
	AxisDownloadConn  *conn,
	AxisSlskdState   **state,
	GError           **error
){
	g_autoptr(GBytes) answer = NULL;
	gsize length = 0;
	const gchar *data;

	if (!ask(conn, API "/application", &answer, error))
		return FALSE;
	data = g_bytes_get_data(answer, &length);
	*state = axis_slskd_parse_state(data, length);
	return *state != NULL || unreadable(error, "it does not say how slskd is");
}

/* ── slskd's folder for Axis ────────────────────────────────────── */

/* The files of @folder, relative to slskd's downloads folder; *@files is
 * %NULL when slskd has no such folder.  (Base64 of the characters that a
 * category and a batch's id have never holds a '/' or a '+'.) */
static gboolean
list_files(
	AxisDownloadConn  *conn,
	const gchar       *folder,
	GPtrArray        **files,
	GError           **error
){
	g_autofree gchar *coded = g_base64_encode((const guchar *)folder, strlen(folder));
	g_autofree gchar *path = g_strconcat(API "/files/downloads/directories/", coded, NULL);
	g_autoptr(GBytes) answer = NULL;
	g_autoptr(GError) local = NULL;
	gsize length = 0;
	const gchar *data;

	*files = NULL;
	if (!ask(conn, path, &answer, &local)) {
		if (answered(conn, local, 404))
			return TRUE;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	data = g_bytes_get_data(answer, &length);
	*files = axis_slskd_parse_files(data, length);
	return *files != NULL || unreadable(error, "it is not a list of files");
}

/* Whether slskd sees in its own folder what Axis puts there: the path mapping
 * leads to slskd's downloads folder. */
static gboolean
check_folder(
	AxisDownloadConn  *conn,
	const gchar       *category,
	GError           **error
){
	const gchar *downloads = axis_download_conn_get_downloads_folder(conn);
	g_autofree gchar *folder = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *place = NULL;
	g_autoptr(GPtrArray) files = NULL;
	gboolean seen = FALSE;
	gboolean ok;
	guint i;

	if (downloads == NULL)
		return fail(error, AXIS_DOWNLOAD_ERROR_SETUP, "slskd's downloads folder is not set here");
	folder = g_strdup_printf("%s/%s", downloads, category);
	if (!axis_download_conn_put_marker(conn, folder, &name, &place, error))
		return FALSE;
	ok = list_files(conn, category, &files, error);
	axis_download_conn_take_marker(conn, folder, name);
	if (!ok)
		return FALSE;
	for (i = 0; files != NULL && i < files->len; i++) {
		const AxisSlskdPlaced *file = g_ptr_array_index(files, i);

		if (g_strcmp0(file->name, name) == 0)
			seen = TRUE;
	}
	if (!seen) {
		g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_SETUP, "slskd does not see the file Axis put in its "
			"downloads folder at %s on the disk: the path mapping does not lead to slskd's downloads folder", place);
		return FALSE;
	}
	axis_download_conn_set_folder_checked(conn);
	return TRUE;
}

/* ── The test ───────────────────────────────────────────────────── */

static gboolean
check_version(
	const gchar  *version,
	gboolean     *newer,
	GError      **error
){
	*newer = FALSE;
	switch (axis_slskd_version_check(version)) {
	case AXIS_SLSKD_VERSION_OK:
		return TRUE;
	case AXIS_SLSKD_VERSION_NEWER:
		*newer = TRUE;
		return TRUE;
	case AXIS_SLSKD_VERSION_OLD:
		g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_SETUP, "Axis needs slskd " AXIS_SLSKD_VERSION_FIRST
			" or later, for its batches; this slskd is %s", version);
		return FALSE;
	case AXIS_SLSKD_VERSION_DEVELOPMENT:
		return fail(error, AXIS_DOWNLOAD_ERROR_SETUP, "this is a development build of slskd, whose version Axis cannot "
			"tell");
	case AXIS_SLSKD_VERSION_MAJOR:
		g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_SETUP, "this slskd is %s, and Axis knows the versions "
			"before 1.0.0 only", version);
		return FALSE;
	default:
		return fail(error, AXIS_DOWNLOAD_ERROR_SETUP, "Axis cannot read the version of this slskd");
	}
}

static gboolean
slskd_test(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *category,
	AxisDownloadTestResult      *result,
	GError                     **error
){
	g_autoptr(GBytes) enabled = NULL;
	g_autoptr(GBytes) version = NULL;
	g_autoptr(GBytes) search = NULL;
	g_autoptr(AxisSlskdState) state = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *nobody = g_uuid_string_random();
	g_autofree gchar *probe = g_strconcat(API "/searches/", nobody, NULL);
	GString *note;
	gboolean newer = FALSE;
	gsize length = 0;
	const gchar *data;
	gint key_needed;

	(void)self;
	/* (Without the key: what it says holds for anyone.) */
	if (!axis_download_conn_get(conn, API "/session/enabled", NULL, &enabled, error))
		return FALSE;
	data = g_bytes_get_data(enabled, &length);
	key_needed = axis_slskd_parse_enabled(data, length);

	if (!ask(conn, API "/application/version", &version, error))
		return FALSE;
	data = g_bytes_get_data(version, &length);
	result->version = axis_slskd_parse_version(data, length);
	if (!check_version(result->version, &newer, error))
		return FALSE;

	if (!ask(conn, probe, &search, &local)) {
		if (answered(conn, local, 403))
			return fail(error, AXIS_DOWNLOAD_ERROR_SETUP, "slskd runs as a relay agent, which takes no searches or "
				"downloads: add the slskd that is the relay's controller, or one without a relay");
		if (!answered(conn, local, 404)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
	}

	if (!read_state(conn, &state, error) || !check_folder(conn, category, error))
		return FALSE;
	result->category_exists = 1;

	note = g_string_new(state->connected && state->logged_in ? "Logged in to Soulseek." :
		"Working, not logged in to Soulseek.");
	if (state->shared_files >= 0 && state->shared_folders >= 0)
		g_string_append_printf(note, " slskd shares %" G_GINT64_FORMAT " %s in %" G_GINT64_FORMAT " %s.",
			state->shared_files, state->shared_files == 1 ? "file" : "files", state->shared_folders,
			state->shared_folders == 1 ? "folder" : "folders");
	if (newer)
		g_string_append_printf(note, " It is newer than the versions of slskd that Axis was checked with (up to %s).",
			AXIS_SLSKD_VERSION_CHECKED);
	if (key_needed == 0)
		g_string_append(note, " slskd takes any request without a key, as an administrator's: switch its authentication "
			"on.");
	result->note = g_string_free(note, FALSE);
	return TRUE;
}

/* ── Adding ─────────────────────────────────────────────────────── */

static AxisSlskdDescription *
description_of(
	const AxisDownloadRelease  *release,
	GError                    **error
){
	g_autofree gchar *problem = NULL;
	AxisSlskdDescription *description = NULL;
	gsize length = 0;
	const gchar *data = release->file != NULL ? g_bytes_get_data(release->file, &length) : NULL;

	if (release->protocol == AXIS_DOWNLOAD_SOULSEEK && data != NULL)
		description = axis_slskd_description_parse(data, length, &problem);
	if (description == NULL)
		g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID,
			"the description of the Soulseek folder cannot be used: %s", problem != NULL ? problem : "there is none");
	return description;
}

static gchar *
slskd_ref_of(
	const AxisDownloadKindInfo  *self,
	const AxisDownloadRelease   *release,
	GError                     **error
){
	g_autoptr(AxisSlskdDescription) description = description_of(release, error);

	(void)self;
	return description != NULL ? axis_slskd_description_ref(description) : NULL;
}

/* Where the files of @part go, in slskd's downloads folder: words of Axis's
 * alone. */
static gchar *
destination_of(
	const gchar *category,
	const gchar *first,
	guint        disc
){
	return disc == 0 ? g_strdup_printf("%s/%s", category, first) : g_strdup_printf("%s/%s/CD%u", category, first, disc);
}

static GBytes *
batch_body(
	const AxisSlskdDescription *description,
	const AxisSlskdPart        *part,
	const gchar                *destination
){
	GString *body = g_string_new("{\"id\":");
	guint i;

	axis_library_json_append_string(body, part->batch);
	if (description->search != NULL) {
		g_string_append(body, ",\"searchId\":");
		axis_library_json_append_string(body, description->search);
	}
	g_string_append(body, ",\"username\":");
	axis_library_json_append_string(body, description->user);
	g_string_append(body, ",\"files\":[");
	for (i = 0; i < part->names->len; i++) {
		g_string_append(body, i > 0 ? ",{\"filename\":" : "{\"filename\":");
		axis_library_json_append_string(body, g_ptr_array_index(part->names, i));
		g_string_append_printf(body, ",\"size\":%" G_GINT64_FORMAT "}", g_array_index(part->sizes, gint64, i));
	}
	g_string_append(body, "],\"options\":{\"destination\":");
	axis_library_json_append_string(body, destination);
	g_string_append(body, "}}");
	return g_string_free_to_bytes(body);
}

/* The release is not taken, for @why (consumed).  What slskd has of its
 * batches so far, @n of @parts, is taken back; when that cannot be seen, it is
 * not known what slskd has, and the layer settles it later. */
static gboolean
not_taken(
	AxisDownloadConn        *conn,
	const AxisSlskdRefPart  *parts,
	guint                    n,
	GError                  *why,
	GError                 **error
){
	g_autoptr(GError) local = NULL;
	gboolean found = FALSE;
	gboolean back = n == 0 || take_back(conn, parts, n, &found, &local);

	if (found)
		axis_download_conn_set_had_part(conn);
	if (back) {
		g_propagate_error(error, why);
		return FALSE;
	}
	g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNCERTAIN, "%s; what slskd took of it could not be taken "
		"back yet (%s)", why->message, local->message);
	g_error_free(why);
	return FALSE;
}

/* What became of the batch @part (the last of @n), which slskd's answer did not
 * say: it is read by its id.  @failed: slskd gave no answer or a 500. */
static gboolean
settle_batch(
	AxisDownloadConn        *conn,
	const AxisSlskdRefPart  *parts,
	guint                    n,
	gboolean                 failed,
	GError                 **error
){
	const AxisSlskdRefPart *part = &parts[n - 1];
	g_autoptr(AxisSlskdBatch) batch = NULL;
	g_autoptr(GError) local = NULL;
	GError *why = NULL;

	if (!read_batch(conn, part->batch, &batch, &local)) {
		if (g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_CANCELLED))
			g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNCERTAIN, "Axis stopped meanwhile");
		else
			g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNCERTAIN, local->message);
		return FALSE;
	}
	if (batch != NULL && batch->transfers->len == part->files)
		return TRUE;
	if (batch != NULL && batch->transfers->len > 0) {
		why = g_error_new(AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNDONE,
			"slskd queued %u of the %u files only, and they were taken back", batch->transfers->len, part->files);
		return not_taken(conn, parts, n, why, error);
	}
	if (batch == NULL && failed) {
		g_autoptr(AxisSlskdState) state = NULL;

		/* (It asks the server for the peer before it makes the batch.) */
		if (read_state(conn, &state, NULL) && !state->logged_in)
			why = g_error_new_literal(AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNDONE, "slskd is not logged in to Soulseek");
	}
	if (why == NULL)
		why = g_error_new_literal(AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_PEER,
			"the person who shares it could not be reached");
	return not_taken(conn, parts, n, why, error);
}

/* Every check of a request again after the wait of @wait_ms before it, whether
 * it is the next disc's or slskd was busy at the last: slskd is logged in, and
 * the caller still wants it.  %FALSE, with what slskd has of the @n batches so
 * far taken back: with BUSY when that is none, so that nothing was asked of
 * anyone, else UNDONE. */
static gboolean
may_go_on(
	AxisDownloadConn           *conn,
	const AxisDownloadRelease  *release,
	const AxisSlskdRefPart     *parts,
	guint                       n,
	guint                       wait_ms,
	GError                    **error
){
	g_autoptr(AxisSlskdState) state = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *stop = NULL;
	gint code = n == 0 ? AXIS_DOWNLOAD_ERROR_BUSY : AXIS_DOWNLOAD_ERROR_UNDONE;

	if (!axis_download_conn_pause(conn, axis_download_conn_wait_ms(conn, wait_ms), &local))
		return not_taken(conn, parts, n, g_steal_pointer(&local), error);
	if (!read_state(conn, &state, &local)) {
		if (n == 0 && !g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_CANCELLED))
			return fail(error, code, "slskd was busy, and then did not say whether it is logged in to Soulseek");
		return not_taken(conn, parts, n, g_steal_pointer(&local), error);
	}
	if (!state->logged_in)
		return not_taken(conn, parts, n, g_error_new_literal(AXIS_DOWNLOAD_ERROR, code, n == 0 ?
			"slskd was busy, and then not logged in to Soulseek" :
			"slskd lost its login to Soulseek before it had every disc"), error);
	if (release->go_on != NULL && !release->go_on(release->go_on_data, &stop))
		return not_taken(conn, parts, n, g_error_new(AXIS_DOWNLOAD_ERROR, code, "it was ended before slskd had %s: %s",
			n == 0 ? "it" : "every disc", stop != NULL ? stop : "it is not wanted now"), error);
	return TRUE;
}

/* One batch, the last of @n, is sent; %TRUE once slskd has every file of it. */
static gboolean
send_batch(
	AxisDownloadConn            *conn,
	const AxisDownloadRelease   *release,
	const AxisSlskdDescription  *description,
	const AxisSlskdRefPart      *parts,
	guint                        n,
	const gchar                 *category,
	GError                     **error
){
	const AxisSlskdPart *part = g_ptr_array_index(description->parts, n - 1);
	g_autofree gchar *destination = destination_of(category, parts[0].batch, part->disc);
	g_autoptr(GBytes) body = batch_body(description, part, destination);
	const gchar *store[3];
	guint busy = 0;

	for (;;) {
		g_autoptr(GBytes) answer = NULL;
		g_autoptr(GError) local = NULL;
		AxisSlskdQueued queued;
		GError *why = NULL;
		guint status;

		if (axis_download_conn_post_within(conn, BATCHES, TYPE, body, own_headers(conn, store),
		        axis_download_conn_wait_ms(conn, AXIS_SLSKD_BATCH_LIMIT_MS), &answer, &local)) {
			gsize length = 0;
			const gchar *data = g_bytes_get_data(answer, &length);

			status = axis_download_conn_get_last_status(conn);
			if (status == 201)
				return TRUE;
			if (!axis_slskd_parse_queued(data, length, &queued) || queued.failures == 0) {
				axis_slskd_queued_clear(&queued);
				return settle_batch(conn, parts, n, FALSE, error);
			}
			if (queued.in_progress) {
				why = g_error_new_literal(AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_EXISTS,
					"slskd is fetching the same files from that person already, for something else");
			} else {
				g_autofree gchar *words = axis_download_conn_words(conn, queued.words);

				why = g_error_new(AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNDONE,
					"slskd did not queue %u of the %u files%s%s", queued.failures, part->names->len,
					words != NULL ? ": " : "", words != NULL ? words : "");
			}
			axis_slskd_queued_clear(&queued);
			return not_taken(conn, parts, n, why, error);
		}
		if (g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_CANCELLED)) {
			g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNCERTAIN, "Axis stopped while slskd was asked");
			return FALSE;
		}
		status = axis_download_conn_get_last_status(conn);
		switch (status) {
		case 400: {
			const gchar *words = axis_download_conn_get_last_words(conn);

			g_warning("downloads: slskd refused Axis's request for a folder of a person on Soulseek (400)");
			why = g_error_new(AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED, "slskd refused Axis's request for it%s%s",
				words != NULL ? ": " : "", words != NULL ? words : "");
			return not_taken(conn, parts, n - 1, why, error);
		}
		case 401:
		case 403:
			return not_taken(conn, parts, n - 1, g_steal_pointer(&local), error);
		case 404:
			why = g_error_new_literal(AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_PEER, "the person who shares it is offline");
			return not_taken(conn, parts, n - 1, why, error);
		case 429:
			if (busy++ < AXIS_SLSKD_BUSY_TRIES) {
				if (may_go_on(conn, release, parts, n - 1, AXIS_SLSKD_BUSY_WAIT_MS, error))
					continue;
				return FALSE;
			}
			/* (With an earlier disc taken back it is not as if nothing was asked.) */
			why = g_error_new_literal(AXIS_DOWNLOAD_ERROR, n == 1 ? AXIS_DOWNLOAD_ERROR_BUSY : AXIS_DOWNLOAD_ERROR_BUSY_PART,
				"slskd is busy with other requests");
			return not_taken(conn, parts, n - 1, why, error);
		default:
			/* 409 (an earlier try made it), 500, no answer, or anything else. */
			return settle_batch(conn, parts, n, status == 0 || status >= 500, error);
		}
	}
}

static gboolean
slskd_add(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const AxisDownloadRelease   *release,
	const gchar                 *category,
	AxisDownloadPriority         priority,
	gchar                      **client_ref,
	GError                     **error
){
	g_autoptr(AxisSlskdDescription) description = description_of(release, error);
	g_autofree gchar *ref = NULL;
	AxisSlskdRefPart parts[AXIS_SLSKD_MAX_PARTS];
	guint n;
	guint i;

	(void)self;
	(void)priority;
	if (description == NULL)
		return FALSE;
	ref = axis_slskd_description_ref(description);
	n = axis_slskd_ref_parse(ref, parts);
	if (n != description->parts->len)
		return fail(error, AXIS_DOWNLOAD_ERROR_INVALID, "the description of the Soulseek folder cannot be used");
	if (!axis_download_conn_folder_checked(conn) && !check_folder(conn, category, error))
		return FALSE;

	for (i = 0; i < n; i++) {
		/* One disc's folder reaches the peer at a time. */
		if (i > 0 && !may_go_on(conn, release, parts, i, AXIS_SLSKD_BATCH_GAP_MS, error))
			return FALSE;
		if (!send_batch(conn, release, description, parts, i + 1, category, error))
			return FALSE;
	}
	*client_ref = g_steal_pointer(&ref);
	return TRUE;
}

/* ── Following ──────────────────────────────────────────────────── */

/* When each download that was taken as never sent was last looked for. */
G_LOCK_DEFINE_STATIC(looks);
static GHashTable *looks;	/* (looks) identifier -> gint64 *, monotonic */

/* Whether @ref is to be looked for now; if so, that it was. */
static gboolean
late_look_due(const gchar *ref)
{
	gint64 now = g_get_monotonic_time();
	gint64 *last;
	gboolean due;

	G_LOCK(looks);
	if (looks == NULL)
		looks = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	last = g_hash_table_lookup(looks, ref);
	due = last == NULL || now - *last >= (gint64)AXIS_SLSKD_LATE_LOOK_S * G_USEC_PER_SEC;
	if (due) {
		if (last == NULL && g_hash_table_size(looks) >= LOOKS_MAX)
			g_hash_table_remove_all(looks);
		last = g_new(gint64, 1);
		*last = now;
		g_hash_table_insert(looks, g_strdup(ref), last);
	}
	G_UNLOCK(looks);
	return due;
}

static void
forget_look(const gchar *ref)
{
	G_LOCK(looks);
	if (looks != NULL)
		g_hash_table_remove(looks, ref);
	G_UNLOCK(looks);
}

void
axis_download_slskd_forget(void)
{
	G_LOCK(looks);
	g_clear_pointer(&looks, g_hash_table_unref);
	G_UNLOCK(looks);
}

/* A download that failed without having been sent: what slskd made of it
 * afterwards goes, with its folder. */
static gboolean
take_back_late(
	AxisDownloadConn        *conn,
	const gchar             *ref,
	const AxisSlskdRefPart  *parts,
	guint                    n,
	GError                 **error
){
	g_autoptr(GError) local = NULL;
	gboolean found = FALSE;

	if (!late_look_due(ref))
		return TRUE;
	if (take_back(conn, parts, n, &found, &local)) {
		if (found)
			axis_download_conn_remove_folder(conn, ref);
		return TRUE;
	}
	/* (slskd does not answer: the whole list fails, as for any other call, and
	 * this was no look.  What it does not let go of waits its hour.) */
	if (g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREACHABLE) ||
	    g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_AUTH) ||
	    g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_SETUP) ||
	    g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_CANCELLED)) {
		forget_look(ref);
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	return TRUE;
}

static AxisDownloadItem *
new_item(
	const gchar *ref,
	const gchar *name,
	const gchar *category
){
	AxisDownloadItem *item = axis_download_item_new();

	item->client_ref = g_strdup(ref);
	item->name = g_strdup(name);
	item->own_name = g_strdup(name);
	item->category = g_strdup(category);
	return item;
}

/* slskd lists a file for each transfer of @batch, of its size, in @folder. */
static gboolean
all_placed(
	AxisDownloadConn      *conn,
	const AxisSlskdBatch  *batch,
	const gchar           *folder,
	gboolean              *placed,
	GError               **error
){
	g_autoptr(GPtrArray) files = NULL;
	g_autoptr(GHashTable) used = g_hash_table_new(NULL, NULL);
	guint t;

	*placed = FALSE;
	if (!list_files(conn, folder, &files, error))
		return FALSE;
	if (files == NULL)
		return TRUE;
	/* (By count and size: a name on disk may differ from the peer's.) */
	for (t = 0; t < batch->transfers->len; t++) {
		const AxisSlskdTransfer *transfer = g_ptr_array_index(batch->transfers, t);
		guint i;

		for (i = 0; i < files->len; i++) {
			const AxisSlskdPlaced *file = g_ptr_array_index(files, i);

			if (file->size == transfer->size && g_hash_table_add(used, GUINT_TO_POINTER(i + 1)))
				break;
		}
		if (i == files->len)
			return TRUE;
	}
	*placed = TRUE;
	return TRUE;
}

/* slskd was restarted while it fetched @batches: Axis's failed transfers go
 * from its list at once, since it asks again, by itself and into another
 * folder, for what is still there when it logs in.  Best effort: what stays
 * goes with the download's removal. */
static gboolean
drop_restarted(
	AxisDownloadConn  *conn,
	GPtrArray         *batches,
	GError           **error
){
	guint i;
	guint t;

	for (i = 0; i < batches->len; i++) {
		const AxisSlskdBatch *batch = g_ptr_array_index(batches, i);

		for (t = 0; t < batch->transfers->len; t++) {
			const AxisSlskdTransfer *transfer = g_ptr_array_index(batch->transfers, t);

			if (transfer->restarted && !transfer->removed && transfer->id != NULL && batch->user != NULL &&
			    !drop_transfer(conn, batch->user, transfer, error))
				return FALSE;
		}
	}
	return TRUE;
}

/* What the batches @batches, every one of @parts, say of the download: into
 * @item. */
static gboolean
judge_batches(
	AxisDownloadConn        *conn,
	const AxisSlskdRefPart  *parts,
	guint                    n,
	GPtrArray               *batches,
	gboolean                 look,
	AxisDownloadItem        *item,
	GError                 **error
){
	const AxisSlskdBatch *first = g_ptr_array_index(batches, 0);
	g_autofree gchar *base = NULL;
	const AxisSlskdTransfer *bad = NULL;
	gint64 size = 0;
	gint64 done = 0;
	gint64 rate = 0;
	gint64 last_end_us = 0;
	guint files = 0;
	guint succeeded = 0;
	guint moving = 0;
	guint unknown = 0;
	guint restarted = 0;
	guint failed = 0;
	guint i;
	guint t;

	/* (Where it was sent: the category may have been changed since.) */
	if (first->destination != NULL) {
		g_auto(GStrv) words = g_strsplit(first->destination, "/", 3);

		if (words[0] != NULL && g_strcmp0(words[1], parts[0].batch) == 0)
			base = g_strdup_printf("%s/%s", words[0], words[1]);
	}
	if (base == NULL)
		base = g_strdup_printf("%s/%s", item->category, parts[0].batch);
	if (axis_download_conn_get_downloads_folder(conn) != NULL)
		item->place = g_strdup_printf("%s/%s", axis_download_conn_get_downloads_folder(conn), base);

	for (i = 0; i < n; i++) {
		const AxisSlskdBatch *batch = g_ptr_array_index(batches, i);

		if (batch->transfers->len != parts[i].files) {
			/* One with no transfer, or too few, is never complete. */
			item->state = AXIS_DOWNLOAD_ITEM_FAILED;
			item->message = g_strdup_printf("slskd has %u of the %u files of it only", batch->transfers->len,
				parts[i].files);
			return TRUE;
		}
		for (t = 0; t < batch->transfers->len; t++) {
			const AxisSlskdTransfer *transfer = g_ptr_array_index(batch->transfers, t);

			files++;
			size += transfer->size;
			done += transfer->state == AXIS_SLSKD_TRANSFER_SUCCEEDED ? transfer->size : MIN(transfer->done, transfer->size);
			if (transfer->state == AXIS_SLSKD_TRANSFER_SUCCEEDED) {
				succeeded++;
				last_end_us = MAX(last_end_us, transfer->ended_us);
			} else if (axis_slskd_transfer_ended(transfer->state)) {
				failed++;
				if (transfer->restarted)
					restarted++;
				else if (bad == NULL)
					bad = transfer;
			} else if (transfer->state == AXIS_SLSKD_TRANSFER_MOVING) {
				moving++;
				rate += transfer->speed;
			} else if (transfer->state == AXIS_SLSKD_TRANSFER_UNKNOWN) {
				unknown++;
			}
		}
	}
	item->size_bytes = size;
	item->done_bytes = done;
	if (restarted > 0 && !drop_restarted(conn, batches, error))
		return FALSE;
	if (failed > 0) {
		static const gchar *const ends[] = {
			[AXIS_SLSKD_TRANSFER_CANCELLED] = "was cancelled",
			[AXIS_SLSKD_TRANSFER_TIMED_OUT] = "took too long",
			[AXIS_SLSKD_TRANSFER_ERRORED] = "failed",
			[AXIS_SLSKD_TRANSFER_REJECTED] = "was refused by the person who shares it",
			[AXIS_SLSKD_TRANSFER_ABORTED] = "was ended by slskd"
		};

		item->state = AXIS_DOWNLOAD_ITEM_FAILED;
		if (bad == NULL) {
			item->message = g_strdup("slskd restarted during the fetch");
		} else {
			g_autofree gchar *words = axis_download_conn_words(conn, bad->why);

			item->message = g_strdup_printf("a file of it %s%s%s", ends[bad->state], words != NULL ? ": " : "",
				words != NULL ? words : "");
		}
		return TRUE;
	}
	if (unknown > 0) {
		item->unreadable = g_strdup("slskd says a state of a transfer that Axis does not know");
		return TRUE;
	}
	if (succeeded < files) {
		item->state = moving > 0 || succeeded > 0 ? AXIS_DOWNLOAD_ITEM_DOWNLOADING : AXIS_DOWNLOAD_ITEM_QUEUED;
		if (moving > 0)
			item->rate_bps = rate;
		if (rate > 0)
			item->eta_s = (size - done) / rate;
		return TRUE;
	}

	/* A success is recorded before the file is moved into its folder. */
	for (i = 0; look && i < n; i++) {
		const AxisSlskdBatch *batch = g_ptr_array_index(batches, i);
		const gchar *folder = batch->destination;
		gboolean placed = FALSE;

		if (folder != NULL && !all_placed(conn, batch, folder, &placed, error))
			return FALSE;
		if (placed)
			continue;
		if (last_end_us != 0 && g_get_real_time() - last_end_us > (gint64)AXIS_SLSKD_MOVE_LIMIT_S * G_USEC_PER_SEC) {
			item->state = AXIS_DOWNLOAD_ITEM_FAILED;
			item->message = g_strdup("slskd had every file an hour ago and did not put them into Axis's folder");
		} else {
			item->state = AXIS_DOWNLOAD_ITEM_DOWNLOADING;
			item->message = g_strdup("slskd has every file and has not put them into Axis's folder yet");
		}
		return TRUE;
	}
	item->state = AXIS_DOWNLOAD_ITEM_COMPLETED;
	item->path = g_strdup(item->place);
	return TRUE;
}

/* One of Axis's downloads at slskd: added to @items, or left out when slskd
 * does not have it. */
static gboolean
list_one(
	AxisDownloadConn            *conn,
	const AxisDownloadKnownRef  *known,
	const gchar                 *category,
	GPtrArray                   *items,
	GError                     **error
){
	g_autoptr(AxisDownloadItem) item = NULL;
	g_autoptr(GPtrArray) batches = g_ptr_array_new_with_free_func((GDestroyNotify)axis_slskd_batch_free);
	g_autoptr(GError) local = NULL;
	AxisSlskdRefPart parts[AXIS_SLSKD_MAX_PARTS];
	guint n = axis_slskd_ref_parse(known->client_ref, parts);
	guint whole = 0;
	guint i;

	if (known->state == AXIS_DOWNLOAD_FAILED)
		return n == 0 || take_back_late(conn, known->client_ref, parts, n, error);
	item = new_item(known->client_ref, n > 0 ? parts[0].batch : known->client_ref, category);
	if (n == 0 || !known->settled) {
		/* (Being sent: nothing of slskd's says yet what became of it.) */
		item->unreadable = g_strdup(n == 0 ? "its identifier is not one of Axis's batches" : "it is being sent now");
		g_ptr_array_add(items, g_steal_pointer(&item));
		return TRUE;
	}
	for (i = 0; i < n; i++) {
		AxisSlskdBatch *batch = NULL;

		if (!read_batch(conn, parts[i].batch, &batch, &local))
			goto unread;
		if (batch == NULL)
			continue;
		g_ptr_array_add(batches, batch);
		if (batch->transfers->len == parts[i].files)
			whole++;
	}
	/* Left while it was sent: whole, or not at all. */
	if (known->state == AXIS_DOWNLOAD_SENDING && whole < n) {
		gboolean found = FALSE;

		if (batches->len == 0)
			return TRUE;
		if (!take_back(conn, parts, n, &found, &local))
			goto unread;
		if (found)
			axis_download_conn_remove_folder(conn, known->client_ref);
		return TRUE;
	}
	if (batches->len == 0)
		return TRUE;
	if (batches->len < n) {
		item->state = AXIS_DOWNLOAD_ITEM_FAILED;
		item->message = g_strdup("slskd no longer has a part of it");
	} else if (!judge_batches(conn, parts, n, batches, known->state != AXIS_DOWNLOAD_COMPLETED, item, &local)) {
		goto unread;
	}
	g_ptr_array_add(items, g_steal_pointer(&item));
	return TRUE;

unread:
	/* One answer that cannot be read keeps that one download as it was; a
	 * client that does not answer, or refuses the key, fails the list. */
	if (!g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREADABLE) &&
	    !g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_FAILED)) {
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	g_clear_pointer(&item, axis_download_item_free);
	item = new_item(known->client_ref, parts[0].batch, category);
	item->unreadable = g_strdup(local->message);
	g_ptr_array_add(items, g_steal_pointer(&item));
	return TRUE;
}

static gboolean
slskd_list(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *category,
	GPtrArray                  **items,
	GError                     **error
){
	g_autoptr(GPtrArray) refs = NULL;
	g_autoptr(GPtrArray) found = g_ptr_array_new_with_free_func((GDestroyNotify)axis_download_item_free);
	g_autoptr(GHashTable) live = g_hash_table_new(g_str_hash, g_str_equal);
	const gchar *tag = category != NULL ? category : axis_download_conn_get_category(conn);
	guint i;

	(void)self;
	*items = NULL;
	if (!axis_download_conn_get_refs(conn, &refs, error))
		return FALSE;
	/* Everything that slskd has is never asked for: with no category, this is
	 * a part of it. */
	if (category == NULL)
		axis_download_conn_set_list_partial(conn);
	for (i = 0; i < refs->len; i++) {
		const AxisDownloadKnownRef *known = g_ptr_array_index(refs, i);

		if (known->state != AXIS_DOWNLOAD_FAILED)
			g_hash_table_add(live, known->client_ref);
	}
	/* Nothing of Axis's: whether it answers is asked all the same. */
	if (g_hash_table_size(live) == 0) {
		g_autoptr(GBytes) answer = NULL;

		if (!ask(conn, API "/application/version", &answer, error))
			return FALSE;
	}
	for (i = 0; i < refs->len; i++) {
		const AxisDownloadKnownRef *known = g_ptr_array_index(refs, i);

		/* (A failed one of the identifier of one that lives is not its own.) */
		if (known->state == AXIS_DOWNLOAD_FAILED && g_hash_table_contains(live, known->client_ref))
			continue;
		if (!list_one(conn, known, tag, found, error))
			return FALSE;
	}
	*items = g_steal_pointer(&found);
	return TRUE;
}

/* ── Removing ───────────────────────────────────────────────────── */

static gboolean
slskd_remove(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *client_ref,
	gboolean                     delete_data,
	GError                     **error
){
	AxisSlskdRefPart parts[AXIS_SLSKD_MAX_PARTS];
	guint n = axis_slskd_ref_parse(client_ref, parts);
	gboolean found = FALSE;

	(void)self;
	(void)delete_data;	/* slskd deletes no files: the folder is the layer's */
	if (n == 0)
		return fail(error, AXIS_DOWNLOAD_ERROR_INVALID, "that is not an identifier of Axis's batches");
	if (!take_back(conn, parts, n, &found, error))
		return FALSE;
	return found || fail(error, AXIS_DOWNLOAD_ERROR_GONE, "slskd does not have that download");
}

static gboolean
slskd_category_folder(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *category,
	gchar                      **folder,
	GError                     **error
){
	const gchar *downloads = axis_download_conn_get_downloads_folder(conn);

	(void)self;
	if (downloads == NULL)
		return fail(error, AXIS_DOWNLOAD_ERROR_REFUSED, "slskd's downloads folder is not set here");
	*folder = g_strdup_printf("%s/%s", downloads, category);
	return TRUE;
}

static gchar *
slskd_folder_name(
	const AxisDownloadKindInfo *self,
	const gchar                *client_ref
){
	AxisSlskdRefPart parts[AXIS_SLSKD_MAX_PARTS];

	(void)self;
	return axis_slskd_ref_parse(client_ref, parts) > 0 ? g_strdup(parts[0].batch) : NULL;
}

/* ── The kind ───────────────────────────────────────────────────── */

static const AxisDownloadKindInfo slskd_kind = {
	.name = AXIS_DOWNLOAD_SLSKD_NAME,
	.label = "slskd",
	.protocol = AXIS_DOWNLOAD_SOULSEEK,
	.secret_label = "API key",
	.category_label = "Axis's folder in it",
	.address_help = "slskd's address, such as http://slskd.example.org:5030. If it is served under a path, put that in "
		"the base path. Axis needs slskd " AXIS_SLSKD_VERSION_FIRST " or later.",
	.test = slskd_test,
	.add = slskd_add,
	.list = slskd_list,
	.remove = slskd_remove,
	.category_folder = slskd_category_folder,
	.rest_api = TRUE,
	.ref_of = slskd_ref_of,
	.reconcile_after_s = AXIS_SLSKD_RECONCILE_S,
	.quick_polls = TRUE,
	.folder_name = slskd_folder_name,
	.default_category = AXIS_DOWNLOAD_SLSKD_CATEGORY
};

const AxisDownloadKindInfo *
axis_download_slskd_kind(void)
{
	return &slskd_kind;
}

/* ── A search through a client ──────────────────────────────────── */

typedef enum
{
	CALL_STATE,
	CALL_ACCOUNT,
	CALL_START,
	CALL_READ,
	CALL_CANCEL,
	CALL_ANSWERS,
	CALL_DELETE,
	CALL_FOLDER,
	CALL_FETCH
} CallKind;

typedef struct
{
	CallKind         which;
	const gchar     *id;
	const gchar     *text;	/* the query, the folder, or a download's identifier */
	const gchar     *user;
	AxisSlskdAnswer  answer;
	gpointer         found;	/* by the kind of the call */
	guint            files;	/* of a download: as many as were asked for */
} Call;

static GBytes *
search_body(
	const gchar *id,
	const gchar *query
){
	GString *body = g_string_new("{\"id\":");

	axis_library_json_append_string(body, id);
	g_string_append(body, ",\"searchText\":");
	axis_library_json_append_string(body, query);
	/* The filters are open: a narrow one would make an answered search look
	 * silent.  What is of use is chosen by Axis. */
	g_string_append_printf(body, ",\"searchTimeout\":%d,\"responseLimit\":%d,\"fileLimit\":%d,\"filterResponses\":true,"
		"\"minimumResponseFileCount\":1,\"maximumPeerQueueLength\":1000000,\"minimumPeerUploadSpeed\":0}",
		AXIS_SLSKD_SEARCH_TIMEOUT, AXIS_SLSKD_MAX_PEERS, AXIS_SLSKD_MAX_FILES);
	return g_string_free_to_bytes(body);
}

/* An answer that says what slskd thinks of the request, for one that is
 * asked. */
static gboolean
own_answer(
	AxisDownloadConn  *conn,
	Call              *call,
	const GError      *failure
){
	guint status = axis_download_conn_get_last_status(conn);

	if (g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_CANCELLED))
		return FALSE;
	if (call->which == CALL_FOLDER && (status >= 500 || (status == 0 &&
	    g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREACHABLE)))) {
		call->answer = AXIS_SLSKD_ANSWER_NOT_REACHED;
		return TRUE;
	}
	switch (status) {
	case 404:
		call->answer = AXIS_SLSKD_ANSWER_ABSENT;
		return call->which != CALL_STATE && call->which != CALL_ACCOUNT && call->which != CALL_START;
	case 400:
		call->answer = AXIS_SLSKD_ANSWER_REFUSED;
		return call->which == CALL_START || call->which == CALL_FOLDER;
	case 409:
		call->answer = AXIS_SLSKD_ANSWER_NOT_READY;
		return call->which == CALL_START;
	case 429:
		call->answer = AXIS_SLSKD_ANSWER_BUSY;
		return call->which == CALL_START || call->which == CALL_FOLDER;
	default:
		return FALSE;
	}
}

/* The batches of a download, as slskd has them now. */
static gboolean
fetch_call(
	AxisDownloadConn  *conn,
	Call              *call,
	GError           **error
){
	g_autoptr(GPtrArray) batches = g_ptr_array_new_with_free_func((GDestroyNotify)axis_slskd_batch_free);
	AxisSlskdRefPart parts[AXIS_SLSKD_MAX_PARTS];
	guint n = axis_slskd_ref_parse(call->text, parts);
	guint i;

	if (n == 0)
		return fail(error, AXIS_DOWNLOAD_ERROR_INVALID, "that is not an identifier of Axis's batches");
	for (i = 0; i < n; i++) {
		AxisSlskdBatch *batch = NULL;

		if (!read_batch(conn, parts[i].batch, &batch, error))
			return FALSE;
		call->files += parts[i].files;
		if (batch != NULL)
			g_ptr_array_add(batches, batch);
	}
	call->found = g_steal_pointer(&batches);
	call->answer = AXIS_SLSKD_ANSWER_OK;
	return TRUE;
}

static gboolean
search_call(
	AxisDownloads              *self,
	const AxisDownloadTarget   *target,
	const AxisDownloadKindInfo *kind,
	AxisDownloadConn           *conn,
	gpointer                    data,
	GError                    **error
){
	Call *call = data;
	g_autofree gchar *path = call->id != NULL ? g_strconcat(API "/searches/", call->id, NULL) : NULL;
	g_autoptr(GBytes) body = NULL;
	g_autoptr(GBytes) answer = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *store[3];
	const gchar *const *headers = own_headers(conn, store);
	gsize length = 0;
	const gchar *text;
	gboolean ok = FALSE;

	(void)self;
	(void)target;
	if (kind != &slskd_kind)
		return fail(error, AXIS_DOWNLOAD_ERROR_INVALID, "that download client is not slskd");
	if (call->which == CALL_FETCH)
		return fetch_call(conn, call, error);
	switch (call->which) {
	case CALL_STATE:
	case CALL_ACCOUNT:
		ok = ask(conn, API "/application", &answer, &local);
		break;
	case CALL_START:
		body = search_body(call->id, call->text);
		ok = axis_download_conn_post(conn, API "/searches", TYPE, body, headers, &answer, &local);
		break;
	case CALL_READ:
		ok = ask(conn, path, &answer, &local);
		break;
	case CALL_CANCEL:
		body = g_bytes_new_static("", 0);
		ok = axis_download_conn_put(conn, path, TYPE, body, headers, &answer, &local);
		break;
	case CALL_ANSWERS: {
		g_autofree gchar *responses = g_strconcat(path, "/responses", NULL);

		ok = ask(conn, responses, &answer, &local);
		break;
	}
	case CALL_DELETE:
		ok = axis_download_conn_delete(conn, path, headers, &answer, &local);
		break;
	case CALL_FOLDER: {
		g_autofree gchar *name = g_uri_escape_string(call->user, NULL, FALSE);
		g_autofree gchar *directory = g_strdup_printf(API "/users/%s/directory", name);
		GString *wanted = g_string_new("{\"directory\":");

		axis_library_json_append_string(wanted, call->text);
		g_string_append_c(wanted, '}');
		body = g_string_free_to_bytes(wanted);
		ok = axis_download_conn_post_within(conn, directory, TYPE, body, headers,
			axis_download_conn_wait_ms(conn, AXIS_SLSKD_LISTING_LIMIT_MS), &answer, &local);
		break;
	}
	case CALL_FETCH:
		break;
	}
	if (!ok) {
		if (own_answer(conn, call, local))
			return TRUE;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	call->answer = AXIS_SLSKD_ANSWER_OK;
	text = g_bytes_get_data(answer, &length);
	switch (call->which) {
	case CALL_STATE:
		call->found = axis_slskd_parse_state(text, length);
		return call->found != NULL || unreadable(error, "it does not say how slskd is");
	case CALL_ACCOUNT:
		call->found = axis_slskd_parse_account(text, length);
		return TRUE;
	case CALL_READ:
		call->found = axis_slskd_parse_search(text, length);
		return call->found != NULL || unreadable(error, "it is not a search");
	case CALL_ANSWERS:
		call->found = axis_slskd_parse_answers(text, length);
		return call->found != NULL || unreadable(error, "it is not the answers of a search, or there are too many");
	case CALL_FOLDER:
		call->found = axis_slskd_parse_listing(text, length);
		return call->found != NULL || unreadable(error, "it is not a folder's files, or there are too many");
	default:
		return TRUE;
	}
}

static gboolean
run(
	AxisDownloads    *downloads,
	gint64            client_id,
	GCancellable     *cancellable,
	Call             *call,
	AxisSlskdAnswer  *answer,
	GError          **error
){
	if (answer != NULL)
		*answer = AXIS_SLSKD_ANSWER_ABSENT;
	if (call->id != NULL && !axis_slskd_id_valid(call->id))
		return fail(error, AXIS_DOWNLOAD_ERROR_INVALID, "that is not a search's identifier");
	if (!axis_download_with_client(downloads, client_id, cancellable, search_call, call, NULL, error))
		return FALSE;
	if (answer != NULL)
		*answer = call->answer;
	return TRUE;
}

gboolean
axis_slskd_get_state(
	AxisDownloads   *downloads,
	gint64           client_id,
	GCancellable    *cancellable,
	AxisSlskdState **state,
	GError         **error
){
	Call call = { .which = CALL_STATE };

	*state = NULL;
	if (!run(downloads, client_id, cancellable, &call, NULL, error))
		return FALSE;
	*state = call.found;
	return TRUE;
}

gboolean
axis_slskd_get_account(
	AxisDownloads  *downloads,
	gint64          client_id,
	GCancellable   *cancellable,
	gchar         **account,
	GError        **error
){
	Call call = { .which = CALL_ACCOUNT };

	*account = NULL;
	if (!run(downloads, client_id, cancellable, &call, NULL, error))
		return FALSE;
	*account = call.found;
	return TRUE;
}

gboolean
axis_slskd_search_start(
	AxisDownloads    *downloads,
	gint64            client_id,
	GCancellable     *cancellable,
	const gchar      *id,
	const gchar      *query,
	AxisSlskdAnswer  *answer,
	GError          **error
){
	Call call = { .which = CALL_START, .id = id, .text = query };

	if (query == NULL || query[0] == '\0' || strlen(query) > AXIS_SLSKD_QUERY_MAX || !g_utf8_validate(query, -1, NULL))
		return fail(error, AXIS_DOWNLOAD_ERROR_INVALID, "that is not a query that Axis sends");
	return run(downloads, client_id, cancellable, &call, answer, error);
}

gboolean
axis_slskd_search_read(
	AxisDownloads    *downloads,
	gint64            client_id,
	GCancellable     *cancellable,
	const gchar      *id,
	AxisSlskdAnswer  *answer,
	AxisSlskdSearch **search,
	GError          **error
){
	Call call = { .which = CALL_READ, .id = id };

	*search = NULL;
	if (!run(downloads, client_id, cancellable, &call, answer, error))
		return FALSE;
	*search = call.found;
	return TRUE;
}

gboolean
axis_slskd_search_cancel(
	AxisDownloads    *downloads,
	gint64            client_id,
	GCancellable     *cancellable,
	const gchar      *id,
	AxisSlskdAnswer  *answer,
	GError          **error
){
	Call call = { .which = CALL_CANCEL, .id = id };

	return run(downloads, client_id, cancellable, &call, answer, error);
}

gboolean
axis_slskd_search_answers(
	AxisDownloads     *downloads,
	gint64             client_id,
	GCancellable      *cancellable,
	const gchar       *id,
	AxisSlskdAnswer   *answer,
	AxisSlskdAnswers **answers,
	GError           **error
){
	Call call = { .which = CALL_ANSWERS, .id = id };

	*answers = NULL;
	if (!run(downloads, client_id, cancellable, &call, answer, error))
		return FALSE;
	*answers = call.found;
	return TRUE;
}

gboolean
axis_slskd_search_delete(
	AxisDownloads    *downloads,
	gint64            client_id,
	GCancellable     *cancellable,
	const gchar      *id,
	AxisSlskdAnswer  *answer,
	GError          **error
){
	Call call = { .which = CALL_DELETE, .id = id };

	return run(downloads, client_id, cancellable, &call, answer, error);
}

gboolean
axis_slskd_folder_list(
	AxisDownloads    *downloads,
	gint64            client_id,
	GCancellable     *cancellable,
	const gchar      *user,
	const gchar      *folder,
	AxisSlskdAnswer  *answer,
	GPtrArray       **folders,
	GError          **error
){
	Call call = { .which = CALL_FOLDER, .text = folder, .user = user };

	*folders = NULL;
	if (!axis_slskd_user_valid(user) || !axis_slskd_name_valid(folder))
		return fail(error, AXIS_DOWNLOAD_ERROR_INVALID, "that is not a folder of a person that Axis asks for");
	if (!run(downloads, client_id, cancellable, &call, answer, error))
		return FALSE;
	*folders = call.found;
	return TRUE;
}

gboolean
axis_slskd_fetch_read(
	AxisDownloads  *downloads,
	gint64          client_id,
	GCancellable   *cancellable,
	const gchar    *client_ref,
	GPtrArray     **batches,
	guint          *files,
	GError        **error
){
	Call call = { .which = CALL_FETCH, .text = client_ref };

	*batches = NULL;
	*files = 0;
	if (!run(downloads, client_id, cancellable, &call, NULL, error))
		return FALSE;
	*batches = call.found;
	*files = call.files;
	return TRUE;
}
