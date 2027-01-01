/*
 * axis-download-slskd-parse.c - slskd's API v0 answers, and Axis's own
 * description of a Soulseek folder, read into checked structures
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "download/axis-download-slskd-parse.h"

#include <string.h>

#include "probe/axis-probe-json.h"

/* The most bytes, and bytes a second, that an answer may say. */
#define BYTES_MAX ((gint64)1 << 50)
#define RATE_MAX  ((gint64)1 << 40)

/* The most of a count (files shared, a queue) that an answer may say. */
#define COUNT_MAX G_GINT64_CONSTANT(1000000000)

/* Characters of slskd's or a peer's own words that are kept. */
#define WORDS_MAX 200

/* The files of slskd's listing of a download's folder, read. */
#define PLACED_MAX 1000

/* ── The plain rules ────────────────────────────────────────────── */

gboolean
axis_slskd_id_valid(const gchar *text)
{
	guint i;

	if (text == NULL || strlen(text) != AXIS_SLSKD_ID_LENGTH)
		return FALSE;
	for (i = 0; i < AXIS_SLSKD_ID_LENGTH; i++) {
		gchar c = text[i];

		if (i == 8 || i == 13 || i == 18 || i == 23) {
			if (c != '-')
				return FALSE;
		} else if (!g_ascii_isdigit(c) && (c < 'a' || c > 'f')) {
			return FALSE;
		}
	}
	return TRUE;
}

/* Whether a name may hold @c: no control character (of either set, and the
 * separators of lines and paragraphs), no bidirectional control, and not the
 * mark that the reader puts in place of bytes that are no text. */
static gboolean
plain_char(gunichar c)
{
	if (c < 0x20 || (c >= 0x7f && c < 0xa0) || c == 0x2028 || c == 0x2029 || c == 0xfffd)
		return FALSE;
	return !(c == 0x061c || c == 0x200e || c == 0x200f || (c >= 0x202a && c <= 0x202e) ||
		(c >= 0x2066 && c <= 0x2069));
}

static gboolean
plain_text(
	const gchar *text,
	gsize        length
){
	const gchar *end = text + length;
	const gchar *p;

	if (!g_utf8_validate(text, (gssize)length, NULL))
		return FALSE;
	for (p = text; p < end; p = g_utf8_next_char(p)) {
		if (!plain_char(g_utf8_get_char(p)))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_slskd_user_valid(const gchar *text)
{
	gsize length = text != NULL ? strlen(text) : 0;
	gunichar first;
	gunichar last;

	if (length == 0 || length > AXIS_SLSKD_USER_MAX || !plain_text(text, length) || strpbrk(text, "/\\%?#") != NULL)
		return FALSE;
	/* (It is a part of an address, and those two are other parts of it.) */
	if (strcmp(text, ".") == 0 || strcmp(text, "..") == 0)
		return FALSE;
	first = g_utf8_get_char(text);
	last = g_utf8_get_char(g_utf8_find_prev_char(text, text + length));
	return !g_unichar_isspace(first) && !g_unichar_isspace(last);
}

gboolean
axis_slskd_name_valid(const gchar *text)
{
	gsize length = text != NULL ? strlen(text) : 0;
	const gchar *part = text;
	gchar separator;

	if (length == 0 || length > AXIS_SLSKD_NAME_MAX || !plain_text(text, length))
		return FALSE;
	separator = strchr(text, '\\') != NULL ? '\\' : '/';
	for (;;) {
		const gchar *end = strchr(part, separator);
		gsize n = end != NULL ? (gsize)(end - part) : strlen(part);

		if (n == 0 || n > AXIS_SLSKD_SEGMENT_MAX || memchr(part, '/', n) != NULL ||
		    (n == 1 && part[0] == '.') || (n == 2 && part[0] == '.' && part[1] == '.'))
			return FALSE;
		if (end == NULL)
			return TRUE;
		part = end + 1;
	}
}

/* ── Plain answers ──────────────────────────────────────────────── */

/* The one JSON value of an answer, or %NULL. */
static AxisJsonDoc *
document(
	const gchar  *data,
	gsize         length,
	AxisJsonType  type
){
	AxisJsonDoc *doc;

	if (data == NULL || length == 0)
		return NULL;
	doc = axis_json_parse(data, length, NULL);
	if (doc != NULL && axis_json_type(axis_json_doc_get_root(doc)) != type)
		g_clear_pointer(&doc, axis_json_doc_free);
	return doc;
}

static gchar *
version_text(const gchar *text)
{
	gsize n = text != NULL ? strlen(text) : 0;
	gsize i;

	if (n == 0 || n > 40)
		return NULL;
	for (i = 0; i < n; i++) {
		if (!g_ascii_isalnum(text[i]) && text[i] != '.' && text[i] != '-' && text[i] != '+')
			return NULL;
	}
	return g_strdup(text);
}

gchar *
axis_slskd_parse_version(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = document(data, length, AXIS_JSON_STRING);
	g_autofree gchar *plain = NULL;

	if (doc != NULL)
		return version_text(axis_json_string(axis_json_doc_get_root(doc)));
	if (data == NULL || length == 0 || length > 200 || memchr(data, '\0', length) != NULL)
		return NULL;
	plain = g_strstrip(g_strndup(data, length));
	return version_text(plain);
}

AxisSlskdVersion
axis_slskd_version_check(const gchar *version)
{
	static const gint first[3] = { 0, 26, 0 };
	static const gint checked[3] = { 0, 26, 2 };
	gint number[3] = { 0, 0, 0 };
	const gchar *p = version;
	guint i;

	for (i = 0; i < 3; i++) {
		guint digits = 0;

		for (; p != NULL && g_ascii_isdigit(*p) && digits < 7; p++, digits++)
			number[i] = number[i] * 10 + (*p - '0');
		if (digits == 0 || digits > 6 || (i < 2 && *p++ != '.'))
			return AXIS_SLSKD_VERSION_UNREADABLE;
	}
	if (*p != '\0' && *p != '-' && *p != '+' && *p != '.')
		return AXIS_SLSKD_VERSION_UNREADABLE;
	if (number[0] == 0 && number[1] == 0 && number[2] == 0)
		return AXIS_SLSKD_VERSION_DEVELOPMENT;
	if (number[0] > 0)
		return AXIS_SLSKD_VERSION_MAJOR;
	for (i = 1; i < 3; i++) {
		if (number[i] != first[i]) {
			if (number[i] < first[i])
				return AXIS_SLSKD_VERSION_OLD;
			break;
		}
	}
	for (i = 1; i < 3; i++) {
		if (number[i] != checked[i])
			return number[i] > checked[i] ? AXIS_SLSKD_VERSION_NEWER : AXIS_SLSKD_VERSION_OK;
	}
	return AXIS_SLSKD_VERSION_OK;
}

gint
axis_slskd_parse_enabled(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = document(data, length, AXIS_JSON_BOOLEAN);
	gboolean on = FALSE;

	if (doc == NULL || !axis_json_get_boolean(axis_json_doc_get_root(doc), &on))
		return -1;
	return on ? 1 : 0;
}

/* ── Fields ─────────────────────────────────────────────────────── */

static gint64
count_member(
	const AxisJsonNode *object,
	const gchar        *name,
	gint64              maximum,
	gint64              fallback
){
	gint64 value = 0;

	return axis_json_get_integer(axis_json_member(object, name), 0, maximum, &value) ? value : fallback;
}

static gboolean
true_member(
	const AxisJsonNode *object,
	const gchar        *name
){
	gboolean value = FALSE;

	return axis_json_get_boolean(axis_json_member(object, name), &value) && value;
}

static gchar *
id_member(
	const AxisJsonNode *object,
	const gchar        *name
){
	const gchar *text = axis_json_string(axis_json_member(object, name));
	g_autofree gchar *lower = NULL;

	if (text == NULL || strlen(text) != AXIS_SLSKD_ID_LENGTH)
		return NULL;
	lower = g_ascii_strdown(text, -1);
	return axis_slskd_id_valid(lower) ? g_steal_pointer(&lower) : NULL;
}

/* A time as .NET writes it ("2026-12-26T10:11:12.1234567Z"), in microseconds;
 * 0 for none.  slskd keeps its times in UTC, and one without a zone is read
 * so. */
static gint64
time_member(
	const AxisJsonNode *object,
	const gchar        *name
){
	const gchar *text = axis_json_string(axis_json_member(object, name));
	g_autoptr(GTimeZone) utc = NULL;
	g_autoptr(GDateTime) when = NULL;

	if (text == NULL || strlen(text) > 40)
		return 0;
	utc = g_time_zone_new_utc();
	when = g_date_time_new_from_iso8601(text, utc);
	if (when == NULL || g_date_time_get_year(when) < 2000)
		return 0;
	return g_date_time_to_unix(when) * G_USEC_PER_SEC + g_date_time_get_microsecond(when);
}

/* Whether the set of flags @words has @flag. */
static gboolean
has_flag(
	const gchar *words,
	const gchar *flag
){
	gsize n = strlen(flag);
	const gchar *p = words;

	while (p != NULL && *p != '\0') {
		const gchar *end;
		gsize length;

		while (*p == ' ' || *p == ',')
			p++;
		end = p + strcspn(p, ",");
		length = (gsize)(end - p);
		while (length > 0 && p[length - 1] == ' ')
			length--;
		if (length == n && g_ascii_strncasecmp(p, flag, n) == 0)
			return TRUE;
		p = end;
	}
	return FALSE;
}

/* ── slskd's state ──────────────────────────────────────────────── */

void
axis_slskd_state_free(AxisSlskdState *state)
{
	if (state == NULL)
		return;
	g_free(state->version);
	g_free(state->server);
	g_free(state);
}

/* A set of flags as it may be shown: letters, commas and spaces. */
static gchar *
flags_text(const gchar *text)
{
	gsize n = text != NULL ? strlen(text) : 0;
	gsize i;

	if (n == 0 || n > 100)
		return NULL;
	for (i = 0; i < n; i++) {
		if (!g_ascii_isalpha(text[i]) && text[i] != ',' && text[i] != ' ')
			return NULL;
	}
	return g_strdup(text);
}

AxisSlskdState *
axis_slskd_parse_state(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = document(data, length, AXIS_JSON_OBJECT);
	const AxisJsonNode *root;
	const AxisJsonNode *server;
	const AxisJsonNode *watchdog;
	const AxisJsonNode *shares;
	AxisSlskdState *state;

	if (doc == NULL)
		return NULL;
	root = axis_json_doc_get_root(doc);
	server = axis_json_member(root, "server");
	if (axis_json_type(server) != AXIS_JSON_OBJECT)
		return NULL;
	watchdog = axis_json_member(root, "connectionWatchdog");
	shares = axis_json_member(root, "shares");
	state = g_new0(AxisSlskdState, 1);
	state->version = version_text(axis_json_string(axis_json_member(axis_json_member(root, "version"), "current")));
	state->server = flags_text(axis_json_string(axis_json_member(server, "state")));
	state->connected = true_member(server, "isConnected");
	state->logged_in = true_member(server, "isLoggedIn");
	state->connecting = true_member(server, "isConnecting");
	state->logging_in = true_member(server, "isLoggingIn");
	state->watchdog_enabled = true_member(watchdog, "isEnabled");
	state->watchdog_attempting = true_member(watchdog, "isAttemptingConnection");
	state->watchdog_vpn = true_member(watchdog, "isAwaitingVpn");
	state->next_attempt_us = time_member(watchdog, "nextAttemptAt");
	state->shared_folders = count_member(shares, "directories", COUNT_MAX, -1);
	state->shared_files = count_member(shares, "files", COUNT_MAX, -1);
	return state;
}

gchar *
axis_slskd_parse_account(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = document(data, length, AXIS_JSON_OBJECT);
	const gchar *name = doc != NULL ? axis_json_string(axis_json_member(axis_json_member(axis_json_doc_get_root(doc),
		"user"), "username")) : NULL;

	return axis_slskd_user_valid(name) ? g_strdup(name) : NULL;
}

/* ── A search ───────────────────────────────────────────────────── */

void
axis_slskd_search_free(AxisSlskdSearch *search)
{
	if (search == NULL)
		return;
	g_free(search->id);
	g_free(search);
}

AxisSlskdSearch *
axis_slskd_parse_search(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = document(data, length, AXIS_JSON_OBJECT);
	const AxisJsonNode *root;
	const gchar *state;
	AxisSlskdSearch *search;

	if (doc == NULL)
		return NULL;
	root = axis_json_doc_get_root(doc);
	state = axis_json_string(axis_json_member(root, "state"));
	if (state == NULL && axis_json_member(root, "isComplete") == NULL)
		return NULL;
	search = g_new0(AxisSlskdSearch, 1);
	search->id = id_member(root, "id");
	search->complete = true_member(root, "isComplete") || has_flag(state, "Completed");
	search->errored = has_flag(state, "Errored");
	search->cancelled = has_flag(state, "Cancelled");
	search->timed_out = has_flag(state, "TimedOut");
	search->responses = (gint)count_member(root, "responseCount", G_MAXINT32, 0);
	search->files = (gint)count_member(root, "fileCount", G_MAXINT32, 0);
	search->locked_files = (gint)count_member(root, "lockedFileCount", G_MAXINT32, 0);
	return search;
}

static void
file_free(gpointer data)
{
	AxisSlskdFile *file = data;

	g_free(file->name);
	g_free(file->hostile);
	g_free(file);
}

static void
peer_free(gpointer data)
{
	AxisSlskdPeer *peer = data;

	g_free(peer->user);
	g_ptr_array_unref(peer->files);
	g_free(peer);
}

void
axis_slskd_answers_free(AxisSlskdAnswers *answers)
{
	if (answers == NULL)
		return;
	g_ptr_array_unref(answers->peers);
	g_free(answers);
}

/* One file; @folder (nullable) is put before its name. */
static AxisSlskdFile *
read_file(
	const AxisJsonNode *node,
	const gchar        *folder,
	gboolean            locked
){
	const gchar *name = axis_json_string(axis_json_member(node, "filename"));
	/* (Between the two stands what the peer's own names have.) */
	g_autofree gchar *full = folder != NULL && name != NULL ? g_strdup_printf("%s%c%s", folder,
		strchr(folder, '/') != NULL ? '/' : '\\', name) : g_strdup(name);
	AxisSlskdFile *file = g_new0(AxisSlskdFile, 1);
	gboolean variable = FALSE;

	/* (A file's own name in a listing holds no separator: one that does would
	 * read as a folder that was not asked for.) */
	if (axis_slskd_name_valid(full) && (folder == NULL || strpbrk(name, "/\\") == NULL))
		file->name = g_steal_pointer(&full);
	else
		file->hostile = g_steal_pointer(&full);
	file->size = count_member(node, "size", BYTES_MAX, 0);
	file->bit_rate = (gint)count_member(node, "bitRate", 100000, 0);
	file->bit_depth = (gint)count_member(node, "bitDepth", 64, 0);
	file->sample_rate = (gint)count_member(node, "sampleRate", 10000000, 0);
	file->length_s = (gint)count_member(node, "length", 10000000, 0);
	file->variable = axis_json_get_boolean(axis_json_member(node, "isVariableBitRate"), &variable) ? variable : -1;
	file->locked = locked || true_member(node, "isLocked");
	return file;
}

static void
read_files(
	const AxisJsonNode *list,
	const gchar        *folder,
	gboolean            locked,
	GPtrArray          *files
){
	guint n = axis_json_type(list) == AXIS_JSON_ARRAY ? axis_json_length(list) : 0;
	guint i;

	for (i = 0; i < n; i++) {
		const AxisJsonNode *node = axis_json_element(list, i);

		if (axis_json_type(node) == AXIS_JSON_OBJECT)
			g_ptr_array_add(files, read_file(node, folder, locked));
	}
}

static guint
list_length(
	const AxisJsonNode *object,
	const gchar        *name
){
	const AxisJsonNode *list = axis_json_member(object, name);

	return axis_json_type(list) == AXIS_JSON_ARRAY ? axis_json_length(list) : 0;
}

AxisSlskdAnswers *
axis_slskd_parse_answers(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = document(data, length, AXIS_JSON_ARRAY);
	const AxisJsonNode *root;
	AxisSlskdAnswers *answers;
	guint i;

	if (doc == NULL)
		return NULL;
	root = axis_json_doc_get_root(doc);
	answers = g_new0(AxisSlskdAnswers, 1);
	answers->peers = g_ptr_array_new_with_free_func(peer_free);
	for (i = 0; i < axis_json_length(root); i++) {
		const AxisJsonNode *node = axis_json_element(root, i);
		const gchar *user = axis_json_string(axis_json_member(node, "username"));
		guint open = list_length(node, "files");
		guint locked = list_length(node, "lockedFiles");
		AxisSlskdPeer *peer;

		if (axis_json_type(node) != AXIS_JSON_OBJECT)
			continue;
		answers->responses++;
		if (!axis_slskd_user_valid(user) || open > AXIS_SLSKD_MAX_PEER_FILES ||
		    locked > AXIS_SLSKD_MAX_PEER_FILES - open || answers->peers->len >= AXIS_SLSKD_MAX_PEERS ||
		    open + locked > AXIS_SLSKD_MAX_FILES - answers->n_files - answers->n_locked) {
			answers->n_left_out++;
			continue;
		}
		peer = g_new0(AxisSlskdPeer, 1);
		peer->user = g_strdup(user);
		peer->free_slot = true_member(node, "hasFreeUploadSlot");
		peer->queue_length = count_member(node, "queueLength", COUNT_MAX, 0);
		peer->speed = count_member(node, "uploadSpeed", RATE_MAX, 0);
		peer->files = g_ptr_array_new_with_free_func(file_free);
		read_files(axis_json_member(node, "files"), NULL, FALSE, peer->files);
		read_files(axis_json_member(node, "lockedFiles"), NULL, TRUE, peer->files);
		answers->n_files += open;
		answers->n_locked += locked;
		g_ptr_array_add(answers->peers, peer);
	}
	return answers;
}

void
axis_slskd_listing_free(AxisSlskdListing *listing)
{
	if (listing == NULL)
		return;
	g_free(listing->folder);
	g_clear_pointer(&listing->files, g_ptr_array_unref);
	g_free(listing);
}

GPtrArray *
axis_slskd_parse_listing(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = length <= AXIS_SLSKD_MAX_LISTING_BYTES ? document(data, length, AXIS_JSON_ARRAY) : NULL;
	g_autoptr(GPtrArray) folders = NULL;
	const AxisJsonNode *root;
	guint files = 0;
	guint i;

	if (doc == NULL)
		return NULL;
	root = axis_json_doc_get_root(doc);
	folders = g_ptr_array_new_with_free_func((GDestroyNotify)axis_slskd_listing_free);
	for (i = 0; i < axis_json_length(root); i++) {
		const AxisJsonNode *node = axis_json_element(root, i);
		const gchar *name = axis_json_string(axis_json_member(node, "name"));
		guint n = list_length(node, "files");
		AxisSlskdListing *listing;

		if (axis_json_type(node) != AXIS_JSON_OBJECT)
			continue;
		if (n > AXIS_SLSKD_MAX_LISTING_FILES - files || folders->len >= AXIS_SLSKD_MAX_LISTING_FILES)
			return NULL;
		files += n;
		listing = g_new0(AxisSlskdListing, 1);
		listing->files = g_ptr_array_new_with_free_func(file_free);
		/* (A folder whose name fails keeps its files, all of them marked.) */
		if (axis_slskd_name_valid(name))
			listing->folder = g_strdup(name);
		read_files(axis_json_member(node, "files"), listing->folder != NULL ? listing->folder : "", FALSE,
			listing->files);
		g_ptr_array_add(folders, listing);
	}
	return g_steal_pointer(&folders);
}

/* ── A batch ────────────────────────────────────────────────────── */

AxisSlskdTransferState
axis_slskd_transfer_state(const gchar *words)
{
	if (words == NULL)
		return AXIS_SLSKD_TRANSFER_UNKNOWN;
	if (has_flag(words, "Completed")) {
		/* (A rejection is told from the rest first: it carries the peer's
		 * words.) */
		if (has_flag(words, "Rejected"))
			return AXIS_SLSKD_TRANSFER_REJECTED;
		if (has_flag(words, "Cancelled"))
			return AXIS_SLSKD_TRANSFER_CANCELLED;
		if (has_flag(words, "TimedOut"))
			return AXIS_SLSKD_TRANSFER_TIMED_OUT;
		if (has_flag(words, "Errored"))
			return AXIS_SLSKD_TRANSFER_ERRORED;
		if (has_flag(words, "Aborted"))
			return AXIS_SLSKD_TRANSFER_ABORTED;
		if (has_flag(words, "Succeeded"))
			return AXIS_SLSKD_TRANSFER_SUCCEEDED;
		return AXIS_SLSKD_TRANSFER_UNKNOWN;
	}
	if (has_flag(words, "InProgress") || has_flag(words, "Initializing"))
		return AXIS_SLSKD_TRANSFER_MOVING;
	if (has_flag(words, "Queued"))
		return has_flag(words, "Remotely") ? AXIS_SLSKD_TRANSFER_QUEUED_THERE : AXIS_SLSKD_TRANSFER_QUEUED_HERE;
	if (has_flag(words, "Requested"))
		return AXIS_SLSKD_TRANSFER_QUEUED_HERE;
	return AXIS_SLSKD_TRANSFER_UNKNOWN;
}

gboolean
axis_slskd_transfer_ended(AxisSlskdTransferState state)
{
	return state >= AXIS_SLSKD_TRANSFER_SUCCEEDED;
}

static void
transfer_free(gpointer data)
{
	AxisSlskdTransfer *transfer = data;

	g_free(transfer->id);
	g_free(transfer->why);
	g_free(transfer);
}

void
axis_slskd_batch_free(AxisSlskdBatch *batch)
{
	if (batch == NULL)
		return;
	g_free(batch->id);
	g_free(batch->user);
	g_free(batch->destination);
	g_ptr_array_unref(batch->transfers);
	g_free(batch);
}

gboolean
axis_slskd_destination_valid(const gchar *text)
{
	g_auto(GStrv) parts = NULL;
	guint n;

	if (text == NULL || strlen(text) > 128)
		return FALSE;
	parts = g_strsplit(text, "/", 4);
	n = g_strv_length(parts);
	if (n < 2 || n > 3 || !axis_download_category_valid(parts[0]) || !axis_slskd_id_valid(parts[1]))
		return FALSE;
	return n == 2 || (parts[2][0] == 'C' && parts[2][1] == 'D' && g_ascii_isdigit(parts[2][2]) && parts[2][2] != '0' &&
		(parts[2][3] == '\0' || (g_ascii_isdigit(parts[2][3]) && parts[2][4] == '\0')));
}

AxisSlskdBatch *
axis_slskd_parse_batch(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = document(data, length, AXIS_JSON_OBJECT);
	g_autofree gchar *id = NULL;
	const AxisJsonNode *root;
	const AxisJsonNode *list;
	const gchar *text;
	AxisSlskdBatch *batch;
	guint i;

	if (doc == NULL)
		return NULL;
	root = axis_json_doc_get_root(doc);
	id = id_member(root, "id");
	if (id == NULL)
		return NULL;
	batch = g_new0(AxisSlskdBatch, 1);
	batch->id = g_steal_pointer(&id);
	batch->transfers = g_ptr_array_new_with_free_func(transfer_free);
	text = axis_json_string(axis_json_member(root, "username"));
	if (axis_slskd_user_valid(text))
		batch->user = g_strdup(text);
	text = axis_json_string(axis_json_member(axis_json_member(root, "options"), "destination"));
	if (axis_slskd_destination_valid(text))
		batch->destination = g_strdup(text);
	list = axis_json_member(root, "transfers");
	batch->cut = list_length(root, "transfers") > AXIS_SLSKD_MAX_TRANSFERS;
	for (i = 0; i < list_length(root, "transfers") && i < AXIS_SLSKD_MAX_TRANSFERS; i++) {
		const AxisJsonNode *node = axis_json_element(list, i);
		AxisSlskdTransfer *transfer = g_new0(AxisSlskdTransfer, 1);

		transfer->id = id_member(node, "id");
		transfer->state = axis_slskd_transfer_state(axis_json_string(axis_json_member(node, "state")));
		transfer->size = count_member(node, "size", BYTES_MAX, 0);
		transfer->done = count_member(node, "bytesTransferred", BYTES_MAX, 0);
		transfer->enqueued_us = time_member(node, "enqueuedAt");
		transfer->ended_us = time_member(node, "endedAt");
		transfer->why = axis_download_text_clean(axis_json_string(axis_json_member(node, "exception")), WORDS_MAX);
		/* (A peer's words are in the same place: its refusal is another state.) */
		transfer->restarted = transfer->state == AXIS_SLSKD_TRANSFER_ERRORED &&
			g_strcmp0(transfer->why, AXIS_SLSKD_RESTART_WORDS) == 0;
		transfer->removed = true_member(node, "removed");
		{
			gdouble speed = 0.0;

			if (axis_json_get_double(axis_json_member(node, "averageSpeed"), 0.0, (gdouble)RATE_MAX, &speed))
				transfer->speed = (gint64)speed;
		}
		g_ptr_array_add(batch->transfers, transfer);
	}
	return batch;
}

void
axis_slskd_queued_clear(AxisSlskdQueued *queued)
{
	g_clear_pointer(&queued->words, g_free);
}

gboolean
axis_slskd_parse_queued(
	const gchar     *data,
	gsize            length,
	AxisSlskdQueued *queued
){
	g_autoptr(AxisJsonDoc) doc = document(data, length, AXIS_JSON_OBJECT);
	const AxisJsonNode *list;
	guint i;

	memset(queued, 0, sizeof(*queued));
	if (doc == NULL)
		return FALSE;
	list = axis_json_member(axis_json_doc_get_root(doc), "failures");
	queued->failures = list_length(axis_json_doc_get_root(doc), "failures");
	queued->in_progress = queued->failures > 0;
	for (i = 0; i < queued->failures; i++) {
		const gchar *words = axis_json_string(axis_json_member(axis_json_element(list, i), "message"));

		if (words != NULL && strstr(words, AXIS_SLSKD_IN_PROGRESS_WORDS) != NULL)
			continue;
		queued->in_progress = FALSE;
		if (queued->words == NULL)
			queued->words = axis_download_text_clean(words, WORDS_MAX);
	}
	return TRUE;
}

/* ── slskd's files ──────────────────────────────────────────────── */

static void
placed_free(gpointer data)
{
	AxisSlskdPlaced *placed = data;

	g_free(placed->folder);
	g_free(placed->name);
	g_free(placed);
}

/* A file's or a folder's own name on slskd's disk, which is a peer's in
 * part. */
static gchar *
own_name(const gchar *text)
{
	gsize n = text != NULL ? strlen(text) : 0;
	const gchar *slash = text != NULL ? strrchr(text, '/') : NULL;

	if (slash != NULL) {
		text = slash + 1;
		n = strlen(text);
	}
	return n > 0 && n <= 255 && plain_text(text, n) ? g_strdup(text) : NULL;
}

static void
read_placed(
	const AxisJsonNode *object,
	const gchar        *folder,
	GPtrArray          *files
){
	const AxisJsonNode *list = axis_json_member(object, "files");
	guint i;

	for (i = 0; i < list_length(object, "files") && files->len < PLACED_MAX; i++) {
		const AxisJsonNode *node = axis_json_element(list, i);
		AxisSlskdPlaced *placed = g_new0(AxisSlskdPlaced, 1);

		placed->folder = g_strdup(folder);
		placed->name = own_name(axis_json_string(axis_json_member(node, "name")));
		placed->size = count_member(node, "length", BYTES_MAX, -1);
		g_ptr_array_add(files, placed);
	}
}

GPtrArray *
axis_slskd_parse_files(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = document(data, length, AXIS_JSON_OBJECT);
	GPtrArray *files;
	const AxisJsonNode *root;
	const AxisJsonNode *list;
	guint i;

	if (doc == NULL)
		return NULL;
	root = axis_json_doc_get_root(doc);
	files = g_ptr_array_new_with_free_func(placed_free);
	read_placed(root, "", files);
	list = axis_json_member(root, "directories");
	for (i = 0; i < list_length(root, "directories") && i < PLACED_MAX; i++) {
		const AxisJsonNode *node = axis_json_element(list, i);
		g_autofree gchar *name = own_name(axis_json_string(axis_json_member(node, "name")));

		if (name != NULL)
			read_placed(node, name, files);
	}
	return files;
}

/* ── Axis's description of a release ────────────────────────────── */

static void
part_free(gpointer data)
{
	AxisSlskdPart *part = data;

	g_free(part->batch);
	g_ptr_array_unref(part->names);
	g_array_unref(part->sizes);
	g_free(part);
}

void
axis_slskd_description_free(AxisSlskdDescription *description)
{
	if (description == NULL)
		return;
	g_free(description->user);
	g_free(description->folder);
	g_free(description->search);
	g_ptr_array_unref(description->parts);
	g_free(description);
}

static gboolean
out_of_shape(
	gchar       **problem,
	const gchar  *words
){
	if (problem != NULL)
		*problem = g_strdup(words);
	return FALSE;
}

static gboolean
read_part(
	const AxisJsonNode    *node,
	AxisSlskdDescription  *description,
	GHashTable            *names,
	gchar                **problem
){
	const AxisJsonNode *files = axis_json_member(node, "files");
	AxisSlskdPart *part = g_new0(AxisSlskdPart, 1);
	gint64 disc = -1;
	guint i;

	part->names = g_ptr_array_new_with_free_func(g_free);
	part->sizes = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_ptr_array_add(description->parts, part);
	if (axis_json_type(axis_json_member(node, "disc")) != AXIS_JSON_NUMBER ||
	    !axis_json_get_integer(axis_json_member(node, "disc"), 0, 99, &disc))
		return out_of_shape(problem, "a part of it names no disc");
	part->disc = (guint)disc;
	part->batch = id_member(node, "batch");
	if (part->batch == NULL)
		return out_of_shape(problem, "a part of it has no identifier");
	for (i = 0; i + 1 < description->parts->len; i++) {
		const AxisSlskdPart *other = g_ptr_array_index(description->parts, i);

		if (other->disc == part->disc)
			return out_of_shape(problem, "two parts of it are of one disc");
		if (strcmp(other->batch, part->batch) == 0)
			return out_of_shape(problem, "two parts of it have one identifier");
	}
	if (axis_json_type(files) != AXIS_JSON_ARRAY || axis_json_length(files) == 0)
		return out_of_shape(problem, "a part of it has no files");
	for (i = 0; i < axis_json_length(files); i++) {
		const gchar *name = axis_json_string(axis_json_member(axis_json_element(files, i), "name"));
		gint64 size = 0;

		if (g_hash_table_size(names) >= AXIS_SLSKD_MAX_BATCH_FILES)
			return out_of_shape(problem, "it has too many files");
		if (!axis_slskd_name_valid(name))
			return out_of_shape(problem, "a file's name is not one that Axis asks for");
		if (!axis_json_get_integer(axis_json_member(axis_json_element(files, i), "size"), 1, AXIS_SLSKD_FILE_BYTES_MAX,
		        &size))
			return out_of_shape(problem, "a file's size is not one that Axis asks for");
		g_ptr_array_add(part->names, g_strdup(name));
		g_array_append_val(part->sizes, size);
		if (!g_hash_table_add(names, g_ptr_array_index(part->names, part->names->len - 1)))
			return out_of_shape(problem, "two of its files have one name");
	}
	return TRUE;
}

AxisSlskdDescription *
axis_slskd_description_parse(
	const gchar  *data,
	gsize         length,
	gchar       **problem
){
	g_autoptr(AxisJsonDoc) doc = document(data, length, AXIS_JSON_OBJECT);
	g_autoptr(AxisSlskdDescription) description = NULL;
	g_autoptr(GHashTable) names = g_hash_table_new(g_str_hash, g_str_equal);
	const AxisJsonNode *root;
	const AxisJsonNode *parts;
	const gchar *text;
	gint64 v = 0;
	guint i;

	if (problem != NULL)
		*problem = NULL;
	if (doc == NULL) {
		out_of_shape(problem, "it is not a description");
		return NULL;
	}
	root = axis_json_doc_get_root(doc);
	description = g_new0(AxisSlskdDescription, 1);
	description->parts = g_ptr_array_new_with_free_func(part_free);
	if (!axis_json_get_integer(axis_json_member(root, "v"), 1, 1, &v)) {
		out_of_shape(problem, "it is of a form that this version of Axis does not know");
		return NULL;
	}
	text = axis_json_string(axis_json_member(root, "user"));
	if (!axis_slskd_user_valid(text)) {
		out_of_shape(problem, "its user name is not one that Axis asks");
		return NULL;
	}
	description->user = g_strdup(text);
	text = axis_json_string(axis_json_member(root, "folder"));
	if (!axis_slskd_name_valid(text)) {
		out_of_shape(problem, "its folder's name is not one that Axis asks for");
		return NULL;
	}
	description->folder = g_strdup(text);
	description->search = id_member(root, "search");
	parts = axis_json_member(root, "parts");
	if (axis_json_type(parts) != AXIS_JSON_ARRAY || axis_json_length(parts) == 0 ||
	    axis_json_length(parts) > AXIS_SLSKD_MAX_PARTS) {
		out_of_shape(problem, "it has no part, or too many");
		return NULL;
	}
	for (i = 0; i < axis_json_length(parts); i++) {
		if (!read_part(axis_json_element(parts, i), description, names, problem))
			return NULL;
	}
	return g_steal_pointer(&description);
}

gchar *
axis_slskd_description_ref(const AxisSlskdDescription *description)
{
	GString *ref = g_string_new(NULL);
	guint i;

	for (i = 0; i < description->parts->len; i++) {
		const AxisSlskdPart *part = g_ptr_array_index(description->parts, i);

		g_string_append_printf(ref, "%s%s:%u", i > 0 ? "+" : "", part->batch, part->names->len);
	}
	return g_string_free(ref, FALSE);
}

guint
axis_slskd_ref_parse(
	const gchar      *ref,
	AxisSlskdRefPart  parts[AXIS_SLSKD_MAX_PARTS]
){
	const gchar *p = ref;
	guint n = 0;

	if (ref == NULL || strlen(ref) > AXIS_DOWNLOAD_REF_MAX)
		return 0;
	for (;;) {
		guint files = 0;
		guint digits = 0;

		if (n == AXIS_SLSKD_MAX_PARTS || strlen(p) < AXIS_SLSKD_ID_LENGTH + 2 || p[AXIS_SLSKD_ID_LENGTH] != ':')
			return 0;
		g_strlcpy(parts[n].batch, p, sizeof(parts[n].batch));
		if (!axis_slskd_id_valid(parts[n].batch))
			return 0;
		for (p += AXIS_SLSKD_ID_LENGTH + 1; g_ascii_isdigit(*p) && digits < 4; p++, digits++)
			files = files * 10 + (guint)(*p - '0');
		if (digits == 0 || digits > 3 || files == 0 || files > AXIS_SLSKD_MAX_BATCH_FILES)
			return 0;
		parts[n++].files = files;
		if (*p == '\0')
			return n;
		if (*p++ != '+')
			return 0;
	}
}
