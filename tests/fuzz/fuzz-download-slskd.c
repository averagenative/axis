/*
 * fuzz-download-slskd.c - libFuzzer target for the reading of slskd's answers
 * and of Axis's description of a Soulseek folder
 * (download/axis-download-slskd-parse.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The first byte chooses what is read: '0' the version and session/enabled;
 * '1' slskd's state; '2' a search; '3' a search's answers; '4' a peer's
 * folder; '5' a batch; '6' what a batch's POST was answered; '7' a list of
 * files; '8' a description; '9' an identifier, the flags of a transfer and the
 * plain rules.  Whatever it is, the parser returns without crashing and
 * without allocating without bound, and what it returns holds to its limits:
 * no user name and no name of a file that fails the rules, no list past its
 * length, no number below its least.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "download/axis-download-slskd-parse.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define MUST(condition) \
	do { \
		if (!(condition)) \
			abort(); \
	} while (0)

static void
check_file(const AxisSlskdFile *file)
{
	MUST(file->name == NULL || axis_slskd_name_valid(file->name));
	/* (One or the other, unless it had no name at all.) */
	MUST(file->name == NULL || file->hostile == NULL);
	MUST(file->size >= 0 && file->bit_rate >= 0 && file->bit_depth >= 0 && file->sample_rate >= 0 && file->length_s >= 0);
	MUST(file->variable >= -1 && file->variable <= 1);
}

static void
check_answers(const AxisSlskdAnswers *answers)
{
	guint files = 0;
	guint i;
	guint k;

	MUST(answers->peers->len <= AXIS_SLSKD_MAX_PEERS);
	MUST(answers->peers->len + answers->n_left_out == answers->responses);
	for (i = 0; i < answers->peers->len; i++) {
		const AxisSlskdPeer *peer = g_ptr_array_index(answers->peers, i);

		MUST(peer->user != NULL && axis_slskd_user_valid(peer->user));
		MUST(peer->files->len <= AXIS_SLSKD_MAX_PEER_FILES);
		MUST(peer->queue_length >= 0 && peer->speed >= 0);
		files += peer->files->len;
		for (k = 0; k < peer->files->len; k++)
			check_file(g_ptr_array_index(peer->files, k));
	}
	MUST(files <= AXIS_SLSKD_MAX_FILES);
}

static void
check_listing(GPtrArray *folders)
{
	guint files = 0;
	guint i;
	guint k;

	for (i = 0; i < folders->len; i++) {
		const AxisSlskdListing *folder = g_ptr_array_index(folders, i);

		MUST(folder->folder == NULL || axis_slskd_name_valid(folder->folder));
		files += folder->files->len;
		for (k = 0; k < folder->files->len; k++)
			check_file(g_ptr_array_index(folder->files, k));
	}
	MUST(files <= AXIS_SLSKD_MAX_LISTING_FILES);
}

static void
check_batch(const AxisSlskdBatch *batch)
{
	guint i;

	MUST(axis_slskd_id_valid(batch->id));
	MUST(batch->user == NULL || axis_slskd_user_valid(batch->user));
	MUST(batch->destination == NULL || axis_slskd_destination_valid(batch->destination));
	MUST(batch->transfers->len <= AXIS_SLSKD_MAX_TRANSFERS);
	for (i = 0; i < batch->transfers->len; i++) {
		const AxisSlskdTransfer *transfer = g_ptr_array_index(batch->transfers, i);

		MUST(transfer->id == NULL || axis_slskd_id_valid(transfer->id));
		MUST(transfer->size >= 0 && transfer->done >= 0 && transfer->speed >= 0);
		MUST(transfer->why == NULL || g_utf8_validate(transfer->why, -1, NULL));
	}
}

static void
check_description(const AxisSlskdDescription *read)
{
	AxisSlskdRefPart parts[AXIS_SLSKD_MAX_PARTS];
	g_autofree gchar *ref = axis_slskd_description_ref(read);
	guint i;
	guint k;

	MUST(axis_slskd_user_valid(read->user));
	MUST(read->parts->len >= 1 && read->parts->len <= AXIS_SLSKD_MAX_PARTS);
	MUST(ref != NULL && axis_download_ref_valid(ref));
	MUST(axis_slskd_ref_parse(ref, parts) == read->parts->len);
	for (i = 0; i < read->parts->len; i++) {
		const AxisSlskdPart *part = g_ptr_array_index(read->parts, i);

		MUST(axis_slskd_id_valid(part->batch) && strcmp(part->batch, parts[i].batch) == 0);
		MUST(part->names->len >= 1 && part->names->len <= AXIS_SLSKD_MAX_BATCH_FILES);
		MUST(part->names->len == parts[i].files && part->sizes->len == part->names->len);
		for (k = 0; k < part->names->len; k++) {
			MUST(axis_slskd_name_valid(g_ptr_array_index(part->names, k)));
			MUST(g_array_index(part->sizes, gint64, k) > 0);
			MUST(g_array_index(part->sizes, gint64, k) <= AXIS_SLSKD_FILE_BYTES_MAX);
		}
	}
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	g_autofree gchar *text = NULL;
	gsize length;

	if (size == 0)
		return 0;
	length = size - 1;
	text = g_strndup((const gchar *)data + 1, length);

	switch (data[0]) {
	case '0': {
		g_autofree gchar *version = axis_slskd_parse_version(text, length);
		gint on = axis_slskd_parse_enabled(text, length);

		MUST(on >= -1 && on <= 1);
		MUST(version == NULL || (strlen(version) >= 1 && strlen(version) <= 40));
		axis_slskd_version_check(version);
		break;
	}
	case '1': {
		g_autoptr(AxisSlskdState) state = axis_slskd_parse_state(text, length);
		g_autofree gchar *account = axis_slskd_parse_account(text, length);

		MUST(account == NULL || g_utf8_validate(account, -1, NULL));
		MUST(state == NULL || (state->shared_files >= -1 && state->shared_folders >= -1 && state->next_attempt_us >= 0));
		break;
	}
	case '2': {
		g_autoptr(AxisSlskdSearch) search = axis_slskd_parse_search(text, length);

		MUST(search == NULL || search->id == NULL || axis_slskd_id_valid(search->id));
		MUST(search == NULL || (search->responses >= 0 && search->files >= 0 && search->locked_files >= 0));
		break;
	}
	case '3': {
		g_autoptr(AxisSlskdAnswers) answers = axis_slskd_parse_answers(text, length);

		if (answers != NULL)
			check_answers(answers);
		break;
	}
	case '4': {
		g_autoptr(GPtrArray) folders = axis_slskd_parse_listing(text, length);

		if (folders != NULL)
			check_listing(folders);
		break;
	}
	case '5': {
		g_autoptr(AxisSlskdBatch) batch = axis_slskd_parse_batch(text, length);

		if (batch != NULL)
			check_batch(batch);
		break;
	}
	case '6': {
		AxisSlskdQueued queued;

		memset(&queued, 0, sizeof(queued));
		if (axis_slskd_parse_queued(text, length, &queued))
			MUST(!queued.in_progress || queued.failures > 0);
		axis_slskd_queued_clear(&queued);
		break;
	}
	case '7': {
		g_autoptr(GPtrArray) files = axis_slskd_parse_files(text, length);
		guint i;

		for (i = 0; files != NULL && i < files->len; i++)
			MUST(((const AxisSlskdPlaced *)g_ptr_array_index(files, i))->size >= -1);
		break;
	}
	case '8': {
		g_autofree gchar *problem = NULL;
		AxisSlskdDescription *read = axis_slskd_description_parse(text, length, &problem);

		MUST((read != NULL) != (problem != NULL));
		if (read != NULL) {
			check_description(read);
			axis_slskd_description_free(read);
		}
		break;
	}
	case '9': {
		AxisSlskdRefPart parts[AXIS_SLSKD_MAX_PARTS];

		MUST(axis_slskd_ref_parse(text, parts) <= AXIS_SLSKD_MAX_PARTS);
		axis_slskd_transfer_ended(axis_slskd_transfer_state(text));
		axis_slskd_user_valid(text);
		axis_slskd_name_valid(text);
		axis_slskd_id_valid(text);
		axis_slskd_destination_valid(text);
		break;
	}
	default:
		break;
	}
	return 0;
}
