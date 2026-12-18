/*
 * axis-web-preview.c - the file handler with byte ranges, and the links
 * for a media player
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * An answer goes through three steps.  The route handler checks the cap
 * and hands the opening to a thread (the database, a read guard on the
 * volume, the path opened beneath it), answering with a deferred response.
 * Back on the main loop the head is put on the paused message, the
 * deferred response is completed with a streaming one (htmx-glib then
 * leaves the message alone and lets it go), and the first piece is read on
 * a thread.  Each piece read is appended to the message's body, which does
 * not accumulate, and the message unpaused; libsoup writes it as the
 * client takes it, pauses itself when it has nothing to write, and emits
 * "wrote-chunk" for each piece written, which asks for the next.  At most
 * two pieces wait in libsoup for each answer.  "finished" or
 * "disconnected" ends the answer; a read still in flight then finds it
 * ended and drops its piece.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "web/axis-web-preview-private.h"
#include "web/axis-web-preview-parse.h"

#include <errno.h>
#include <fcntl.h>
#include <sodium.h>
#include <string.h>
#include <unistd.h>

#include "storage/axis-storage-error.h"
#include "storage/axis-storage-open.h"
#include "storage/axis-volume-guard.h"
#include "transcode/axis-conversion-trial-file.h"
#include "web/axis-secret.h"
#include "web/axis-web-auth-portal.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-headers.h"
#include "web/axis-web-storage-private.h"

#define LINK_PURPOSE   "axis preview link v1:"
#define LINK_MAC_BYTES 32
/* A link that ends further ahead than a link is made for was not made by
 * this rule (a little slack for the clock). */
#define LINK_SLACK_S   60
/* Places under the cap that answers through links never take. */
#define LINK_RESERVED  2
/* Pieces waiting in libsoup for one answer, at most. */
#define MAX_QUEUED     2
/* How long stopping waits for reads still on a thread. */
#define STOP_READS_US  (10 * G_USEC_PER_SEC)

G_STATIC_ASSERT(sizeof(LINK_PURPOSE) > 1);

/* ── The object ─────────────────────────────────────────────────── */

AxisWebPreview *
axis_web_preview_new(
	AxisStorage                 *storage,
	AxisProbe                   *probe,
	AxisConversions             *conversions,
	const AxisWebPreviewOptions *options
){
	AxisWebPreview *self;

	g_return_val_if_fail(storage != NULL, NULL);
	g_return_val_if_fail(probe != NULL, NULL);

	self = g_new0(AxisWebPreview, 1);
	self->refs = 1;
	self->storage = axis_storage_ref(storage);
	self->probe = axis_probe_ref(probe);
	self->conversions = conversions != NULL ? axis_conversions_ref(conversions) : NULL;
	randombytes_buf(self->key, sizeof(self->key));
	self->max_streams = options != NULL && options->max_streams > 0 ? options->max_streams :
		AXIS_WEB_PREVIEW_MAX_STREAMS;
	self->chunk_bytes = options != NULL && options->chunk_bytes > 0 ? options->chunk_bytes :
		AXIS_WEB_PREVIEW_CHUNK_BYTES;
	self->stall_us = (options != NULL && options->stall_ms > 0 ? (gint64)options->stall_ms * 1000 :
		(gint64)AXIS_WEB_PREVIEW_STALL_S * G_USEC_PER_SEC);
	self->tick_ms = options != NULL && options->tick_ms > 0 ? options->tick_ms :
		(guint)MAX(self->stall_us / 4000, 1);
	self->live = g_hash_table_new(g_direct_hash, g_direct_equal);
	return self;
}

AxisWebPreview *
axis_web_preview_ref(AxisWebPreview *self)
{
	g_return_val_if_fail(self != NULL, NULL);

	self->refs++;
	return self;
}

void
axis_web_preview_unref(AxisWebPreview *self)
{
	if (self == NULL || --self->refs > 0)
		return;
	if (self->tick_id != 0)
		g_source_remove(self->tick_id);
	g_hash_table_unref(self->live);
	sodium_memzero(self->key, sizeof(self->key));
	if (self->conversions != NULL)
		axis_conversions_unref(self->conversions);
	if (self->import != NULL)
		axis_import_unref(self->import);
	axis_probe_unref(self->probe);
	axis_storage_unref(self->storage);
	g_free(self);
}

void
axis_web_preview_set_import(
	AxisWebPreview *self,
	AxisImport     *import
){
	g_return_if_fail(self != NULL);

	if (import != NULL)
		axis_import_ref(import);
	if (self->import != NULL)
		axis_import_unref(self->import);
	self->import = import;
}

gint64
axis_web_preview_now_s(AxisWebPreview *self)
{
	return g_get_real_time() / G_USEC_PER_SEC + self->offset_s;
}

guint
axis_web_preview_get_n_busy(AxisWebPreview *self)
{
	return self->busy;
}

void
axis_web_preview_set_time_offset(
	AxisWebPreview *self,
	gint64          offset_s
){
	self->offset_s = offset_s;
}

/* ── Links ──────────────────────────────────────────────────────── */

/* The signature of a link: a keyed BLAKE2b of what it names, URL-safe
 * base64 without padding (AXIS_PREVIEW_LINK_MAC_LEN characters). */
static gchar *
link_mac(
	AxisWebPreview *self,
	gboolean        trial,
	gint64          id,
	gint64          until
){
	g_autofree gchar *text = g_strdup_printf("%s.%" G_GINT64_FORMAT ".%" G_GINT64_FORMAT, trial ? "trial" : "file",
		id, until);
	crypto_generichash_state state;
	guint8 out[LINK_MAC_BYTES];
	gchar encoded[AXIS_PREVIEW_LINK_MAC_LEN + 1];

	G_STATIC_ASSERT(sizeof(encoded) == sodium_base64_ENCODED_LEN(LINK_MAC_BYTES,
		sodium_base64_VARIANT_URLSAFE_NO_PADDING));

	crypto_generichash_init(&state, self->key, sizeof(self->key), sizeof(out));
	crypto_generichash_update(&state, (const guint8 *)LINK_PURPOSE, strlen(LINK_PURPOSE));
	crypto_generichash_update(&state, (const guint8 *)text, strlen(text));
	crypto_generichash_final(&state, out, sizeof(out));
	sodium_bin2base64(encoded, sizeof(encoded), out, sizeof(out), sodium_base64_VARIANT_URLSAFE_NO_PADDING);
	sodium_memzero(out, sizeof(out));
	return g_strdup(encoded);
}

gchar *
axis_web_preview_link_path(
	AxisWebPreview *self,
	gboolean        trial,
	gint64          id,
	gint64          until
){
	g_autofree gchar *mac = link_mac(self, trial, id, until);

	return g_strdup_printf(AXIS_WEB_PREVIEW_LINK_PREFIX "%s/%" G_GINT64_FORMAT ".%" G_GINT64_FORMAT ".%s",
		trial ? "trial" : "file", id, until, mac);
}

/* ── Answers that are not a file ────────────────────────────────── */

static HtmxResponse *
refusal(
	HtmxRequest *request,
	guint        status,
	const gchar *heading,
	const gchar *message,
	gboolean     retry
){
	HtmxResponse *response = axis_web_error_respond(request, status, heading, message);

	if (retry) {
		g_autofree gchar *after = g_strdup_printf("%d", AXIS_WEB_PREVIEW_RETRY_S);

		htmx_response_add_header(response, "Retry-After", after);
	}
	return response;
}

static HtmxResponse *
not_found(HtmxRequest *request)
{
	return refusal(request, 404, "Not found", "There is nothing at this address.", FALSE);
}

static HtmxResponse *
too_many(HtmxRequest *request)
{
	return refusal(request, 503, "Too many files playing", "Axis is already sending as many files to players as "
		"it allows at once. Close a player you no longer use, or wait a few seconds and try again.", TRUE);
}

static HtmxResponse *
stopping(HtmxRequest *request)
{
	return refusal(request, 503, "Axis is stopping", "Axis is stopping, so it plays nothing now. Try again once it "
		"has started again.", TRUE);
}

/* ── Streams ────────────────────────────────────────────────────── */

typedef struct
{
	gint               refs;	/* main loop: the live set's, a read's */
	AxisWebPreview    *owner;	/* owned reference */
	SoupServerMessage *message;	/* owned reference; NULL once the answer ended */
	gulong             wrote_id;
	gulong             finished_id;
	gulong             disconnected_id;
	gint               fd;
	guint64            next;	/* the next byte to read */
	guint64            end;		/* one past the last byte to send */
	guint              queued;	/* pieces appended and not yet written */
	gboolean           reading;
	gint64             last_progress_us;	/* the client last took a piece, or one began to wait */
	gboolean           link;	/* asked for through a link */
	gint64             until;	/* a link's end, in the links' seconds; 0 for none */
} Stream;

static void start_read(Stream *stream);

/* A place under the cap is given back. */
static void
give_back(
	AxisWebPreview *self,
	gboolean        link
){
	self->busy--;
	if (link)
		self->link_busy--;
}

static Stream *
stream_ref(Stream *stream)
{
	stream->refs++;
	return stream;
}

static void
stream_unref(Stream *stream)
{
	if (--stream->refs > 0)
		return;
	if (stream->fd >= 0)
		close(stream->fd);
	axis_web_preview_unref(stream->owner);
	g_free(stream);
}

static void
stop_tick(AxisWebPreview *self)
{
	if (g_hash_table_size(self->live) == 0 && self->tick_id != 0) {
		g_source_remove(self->tick_id);
		self->tick_id = 0;
	}
}

/* The answer is over (written, or the client went away): its handlers go,
 * and its place under the cap is free.  Safe to call again. */
static void
stream_end(Stream *stream)
{
	AxisWebPreview *self = stream->owner;
	SoupServerMessage *message = stream->message;

	if (message == NULL)
		return;
	stream->message = NULL;
	g_signal_handler_disconnect(message, stream->wrote_id);
	g_signal_handler_disconnect(message, stream->finished_id);
	g_signal_handler_disconnect(message, stream->disconnected_id);
	g_object_unref(message);
	g_hash_table_remove(self->live, stream);
	give_back(self, stream->link);
	stop_tick(self);
	stream_unref(stream);
}

/*
 * Cuts the answer off: libsoup would otherwise hold what is queued until
 * the client read it, or the client would wait for bytes that never come.
 * The connection is taken from libsoup and closed (as the hub does).
 */
static void
stream_drop(Stream *stream)
{
	GIOStream *io;

	if (stream->message == NULL)
		return;
	stream_ref(stream);
	io = soup_server_message_steal_connection(stream->message);
	if (io != NULL) {
		g_io_stream_close(io, NULL, NULL);
		g_object_unref(io);
	}
	/* Stealing may already have ended it. */
	stream_end(stream);
	stream_unref(stream);
}

static void
on_wrote_chunk(
	SoupServerMessage *message,
	gpointer           user_data
){
	Stream *stream = user_data;

	if (stream->queued > 0)
		stream->queued--;
	stream->last_progress_us = g_get_monotonic_time();
	start_read(stream);
}

static void
on_ended(
	SoupServerMessage *message,
	gpointer           user_data
){
	stream_end(user_data);
}

typedef struct
{
	gint    fd;	/* the stream's: open until the read is answered */
	guint64 offset;
	gsize   length;
} ReadJob;

static void
read_thread(
	GTask        *task,
	gpointer      source,
	gpointer      task_data,
	GCancellable *cancellable
){
	ReadJob *job = task_data;
	guint8 *buffer = g_malloc(job->length);
	gsize done = 0;

	while (done < job->length) {
		gssize n = pread(job->fd, buffer + done, job->length - done, (off_t)(job->offset + done));

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			gint err = errno;

			g_free(buffer);
			g_task_return_new_error(task, G_IO_ERROR, g_io_error_from_errno(err), "the file could not be read: %s",
				g_strerror(err));
			return;
		}
		if (n == 0)
			break;
		done += (gsize)n;
	}
	if (done < job->length) {
		g_free(buffer);
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED,
			"the file became shorter while it was being sent");
		return;
	}
	g_task_return_pointer(task, g_bytes_new_take(buffer, done), (GDestroyNotify)g_bytes_unref);
}

static void
read_done(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Stream *stream = user_data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) bytes = g_task_propagate_pointer(G_TASK(result), &error);

	stream->reading = FALSE;
	stream->owner->reads--;
	if (stream->message == NULL) {
		/* The client went away meanwhile: nothing more is read. */
		stream_unref(stream);
		return;
	}
	if (bytes == NULL) {
		g_message("preview: an answer was cut off: %s", error->message);
		stream_drop(stream);
		stream_unref(stream);
		return;
	}
	if (stream->queued == 0)
		stream->last_progress_us = g_get_monotonic_time();
	soup_message_body_append_bytes(soup_server_message_get_response_body(stream->message), bytes);
	stream->queued++;
	soup_server_message_unpause(stream->message);
	start_read(stream);
	stream_unref(stream);
}

/* Reads the next piece on a thread, unless one is being read, enough wait
 * for the client, or everything was read. */
static void
start_read(Stream *stream)
{
	g_autoptr(GTask) task = NULL;
	ReadJob *job;

	if (stream->message == NULL || stream->reading || stream->queued >= MAX_QUEUED || stream->next >= stream->end)
		return;
	job = g_new0(ReadJob, 1);
	job->fd = stream->fd;
	job->offset = stream->next;
	job->length = (gsize)MIN((guint64)stream->owner->chunk_bytes, stream->end - stream->next);
	stream->next += job->length;
	stream->reading = TRUE;
	stream->owner->reads++;
	task = g_task_new(NULL, NULL, read_done, stream_ref(stream));
	g_task_set_task_data(task, job, g_free);
	g_task_run_in_thread(task, read_thread);
}

/* Cuts off every answer whose client has taken nothing for too long while
 * a piece waited for it, and every answer through a link once the link has
 * ended (a link is for 4 hours, not for as long as the player reads). */
static gboolean
on_tick(gpointer user_data)
{
	AxisWebPreview *self = user_data;
	g_autoptr(GPtrArray) stalled = g_ptr_array_new();
	GHashTableIter iter;
	gpointer key;
	gint64 now = g_get_monotonic_time();
	gint64 now_s = axis_web_preview_now_s(self);
	guint i;

	g_hash_table_iter_init(&iter, self->live);
	while (g_hash_table_iter_next(&iter, &key, NULL)) {
		Stream *stream = key;

		if ((stream->queued > 0 && now - stream->last_progress_us >= self->stall_us) ||
		    (stream->until != 0 && now_s > stream->until))
			g_ptr_array_add(stalled, stream_ref(stream));
	}
	for (i = 0; i < stalled->len; i++) {
		Stream *stream = g_ptr_array_index(stalled, i);

		g_debug("preview: cutting off a client that stopped reading, or a link that ended");
		stream_drop(stream);
		stream_unref(stream);
	}
	if (g_hash_table_size(self->live) == 0) {
		self->tick_id = 0;
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

/* ── Opening ────────────────────────────────────────────────────── */

typedef struct
{
	AxisWebPreview *owner;		/* owned reference */
	HtmxRequest    *request;	/* owned reference */
	HtmxResponse   *deferred;	/* owned reference */
	gboolean        trial;
	gint64          id;
	gint            position;	/* >= 0: the file at this position of the import @id */
	gint64          until;		/* a link's end; 0 when asked for by an administrator */
	/* An attachment: its resolver, on the thread, and what it decided. */
	AxisWebPreviewResolveFunc resolve;
	gpointer        resolve_data;
	GDestroyNotify  resolve_free;
	gchar          *disposition;	/* set when the file was found */
	const gchar    *attachment_type;
	/* What the thread found. */
	gint            fd;
	struct stat     st;
	const gchar    *content_type;	/* static */
	guint           status;		/* a refusal's, when fd < 0 */
	const gchar    *heading;
	const gchar    *message;
	gchar          *message_owned;	/* what @message points at, when it is not static */
	gboolean        retry;
	GError         *error;		/* an unexpected failure */
} Open;

static void
open_free(Open *open)
{
	if (open->fd >= 0)
		close(open->fd);
	g_clear_error(&open->error);
	g_free(open->message_owned);
	if (open->resolve_free != NULL)
		open->resolve_free(open->resolve_data);
	g_free(open->disposition);
	g_object_unref(open->deferred);
	g_object_unref(open->request);
	axis_web_preview_unref(open->owner);
	g_free(open);
}

static void
refuse(
	Open        *open,
	guint        status,
	const gchar *heading,
	const gchar *message
){
	open->status = status;
	open->heading = heading;
	open->message = message;
	open->retry = status == 503;
}

#define AWAY_HEADING "The disk is not there"
#define AWAY_TEXT    "The disk that holds this file is offline or does not answer. Try again when it is back."
#define GONE_HEADING "The file is gone"
#define NOT_PLAYED   "Not played"
#define NOT_PLAYED_TEXT "Axis does not play this file: a symbolic link, another disk, or something that is " \
	"not a regular file is where the file should be."

/* A refusal for a storage error, or the error kept for a 500. */
static void
refuse_for(
	Open        *open,
	GError     **error,
	const gchar *gone_text
){
	GError *e = *error;

	if (g_error_matches(e, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_UNAVAILABLE))
		refuse(open, 503, AWAY_HEADING, AWAY_TEXT);
	else if (g_error_matches(e, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND) ||
	         g_error_matches(e, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
		refuse(open, 404, GONE_HEADING, gone_text);
	else if (g_error_matches(e, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED) ||
	         g_error_matches(e, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID))
		refuse(open, 403, NOT_PLAYED, NOT_PLAYED_TEXT);
	else
		open->error = g_steal_pointer(error);
}

/* A library file: its record, its library folder, then the path opened
 * beneath its volume's proven top. */
static void
open_file(Open *open)
{
	AxisWebPreview *self = open->owner;
	g_autoptr(AxisFileView) view = NULL;
	g_autoptr(AxisRootInfo) root = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	AxisStorageOpenStatus status;
	gint saved = 0;

	if (!axis_probe_get_file_view(self->probe, open->id, &view, &error)) {
		if (g_error_matches(error, AXIS_PROBE_ERROR, AXIS_PROBE_ERROR_NOT_FOUND))
			refuse(open, 404, "Not found", "There is no such file in the library.");
		else
			open->error = g_steal_pointer(&error);
		return;
	}
	/* An attachment's file is any kind: its resolver decided. */
	if (open->resolve == NULL && g_strcmp0(view->kind, "video") != 0 && g_strcmp0(view->kind, "audio") != 0) {
		refuse(open, 404, "Not found", "Axis plays video and audio files only.");
		return;
	}
	/* A known library folder, on the file's own volume. */
	if (!axis_storage_get_root(self->storage, view->root_id, &root, &error) || root->volume_id != view->volume_id) {
		if (error == NULL || g_error_matches(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND))
			refuse(open, 403, NOT_PLAYED, "Axis does not play this file: it is not in a library folder Axis knows.");
		else
			open->error = g_steal_pointer(&error);
		return;
	}
	guard = axis_volume_guard_acquire(self->storage, view->volume_id, AXIS_VOLUME_INTENT_READ, &error);
	if (guard == NULL) {
		refuse_for(open, &error, "The disk that held this file is not known to Axis any more.");
		return;
	}
	status = axis_storage_open_file_beneath(axis_volume_guard_get_fd(guard), root->rel_path, view->rel_path,
		&open->fd, &open->st, &saved);
	switch (status) {
	case AXIS_STORAGE_OPEN_OK:
		break;
	case AXIS_STORAGE_OPEN_MISSING:
		/* Not there, as long as the volume is still the one proven. */
		if (!axis_volume_guard_check(guard, NULL))
			refuse(open, 503, AWAY_HEADING, AWAY_TEXT);
		else
			refuse(open, 404, GONE_HEADING, "The file is not on the disk any more. The next scan of its library "
				"folder takes it off the list.");
		return;
	case AXIS_STORAGE_OPEN_INVALID:
	case AXIS_STORAGE_OPEN_NOT_CONTAINED:
		refuse(open, 403, NOT_PLAYED, NOT_PLAYED_TEXT);
		return;
	default:
		g_set_error(&open->error, G_IO_ERROR, g_io_error_from_errno(saved), "file %" G_GINT64_FORMAT
			" could not be opened to be played: %s", open->id, g_strerror(saved));
		return;
	}
	if (open->resolve != NULL)
		open->content_type = open->attachment_type;
	else
		open->content_type = axis_preview_content_type(view->info != NULL ? view->info->container : NULL,
			view->rel_path, view->info != NULL ? view->info->video_streams > 0 : g_strcmp0(view->kind, "video") == 0);
}

/* An attachment: its resolver decides the file, then it is opened as a
 * library file is. */
static void
open_attachment(Open *open)
{
	AxisWebPreviewAttachment attachment;
	g_autoptr(GError) error = NULL;

	memset(&attachment, 0, sizeof(attachment));
	attachment.fd = -1;
	if (!open->resolve(open->resolve_data, &attachment, &error)) {
		open->error = g_steal_pointer(&error);
		g_free(attachment.name);
		if (attachment.fd > 0)
			close(attachment.fd);
		return;
	}
	if (attachment.fd > 0) {
		/* A file the resolver opened itself: sent as it is. */
		open->fd = attachment.fd;
		open->st = attachment.st;
		open->attachment_type = attachment.content_type != NULL ? attachment.content_type :
			"application/octet-stream";
		open->content_type = open->attachment_type;
		open->disposition = axis_web_preview_disposition(attachment.name);
		g_free(attachment.name);
		return;
	}
	if (attachment.file_id <= 0) {
		refuse(open, attachment.status != 0 ? attachment.status : 404, attachment.heading != NULL ?
			attachment.heading : "Not found", attachment.message != NULL ? attachment.message :
			"There is nothing at this address.");
		g_free(attachment.name);
		return;
	}
	open->id = attachment.file_id;
	open->attachment_type = attachment.content_type != NULL ? attachment.content_type : "application/octet-stream";
	open->disposition = axis_web_preview_disposition(attachment.name);
	g_free(attachment.name);
	open_file(open);
}

/* A character the ASCII name keeps (section 6c of books' design). */
static gboolean
disposition_ascii(gunichar u)
{
	return (u < 0x80 && g_ascii_isalnum((gchar)u)) || u == ' ' || u == '.' || u == '-' || u == '_' || u == '(' ||
		u == ')';
}

#define DISPOSITION_MAX_CHARS 120	/* the name, its extension included */
#define DISPOSITION_MAX_ASCII 60	/* the ASCII name before its extension */
#define DISPOSITION_MAX_EXT   10	/* bytes of an extension, its dot included */

gchar *
axis_web_preview_disposition(const gchar *name)
{
	GString *out = g_string_new("attachment; filename=\"");
	const gchar *text = name != NULL && name[0] != '\0' && g_utf8_validate(name, -1, NULL) ? name : "book";
	const gchar *dot = strrchr(text, '.');
	g_autofree gchar *base = NULL;
	g_autofree gchar *cut = NULL;
	const gchar *ext = "";
	const guchar *p;
	const gchar *c;
	glong room;
	guint n;

	/* The extension: a dot and 1 to 9 letters or digits at the end, never
	 * the whole name. */
	if (dot != NULL && dot != text && strlen(dot) >= 2 && strlen(dot) <= DISPOSITION_MAX_EXT) {
		for (c = dot + 1; *c != '\0' && g_ascii_isalnum(*c); c++)
			;
		if (*c == '\0')
			ext = dot;
	}
	base = g_strndup(text, (gsize)(ext[0] != '\0' ? ext - text : (gssize)strlen(text)));
	/* At most 120 characters in all, cut on a character boundary. */
	room = DISPOSITION_MAX_CHARS - (glong)strlen(ext);
	if (g_utf8_strlen(base, -1) > room) {
		gchar *shorter = g_utf8_substring(base, 0, room);

		g_free(base);
		base = shorter;
	}
	cut = g_strconcat(base, ext, NULL);

	/* The ASCII name: a character at a time, at most 60 before the
	 * extension. */
	for (c = base, n = 0; *c != '\0' && n < DISPOSITION_MAX_ASCII; c = g_utf8_next_char(c), n++) {
		gunichar u = g_utf8_get_char(c);

		g_string_append_c(out, disposition_ascii(u) ? (gchar)u : '_');
	}
	g_string_append(out, ext);
	g_string_append(out, "\"; filename*=UTF-8''");
	for (p = (const guchar *)cut; *p != '\0'; p++) {
		if (g_ascii_isalnum(*p) || *p == '.' || *p == '-' || *p == '_')
			g_string_append_c(out, (gchar)*p);
		else
			g_string_append_printf(out, "%%%02X", *p);
	}
	return g_string_free(out, FALSE);
}

/* A kept trial: its record, then its name in the volume's work area. */
static void
open_trial(Open *open)
{
	AxisWebPreview *self = open->owner;
	g_autoptr(AxisConversionTrialFile) trial = NULL;
	g_autoptr(GError) error = NULL;

	if (self->conversions == NULL) {
		refuse(open, 404, "Not found", "There is nothing at this address.");
		return;
	}
	if (!axis_conversions_trial_file(self->conversions, open->id, &trial, &error)) {
		open->error = g_steal_pointer(&error);
		return;
	}
	if (trial == NULL) {
		refuse(open, 404, GONE_HEADING, "This conversion has no trial file kept aside: it is not a trial, it is not "
			"done, or its file was removed.");
		return;
	}
	open->fd = axis_conversions_open_trial_file(self->conversions, trial, &open->st, &error);
	if (open->fd < 0) {
		refuse_for(open, &error, "The trial's file is not in the disk's work area any more.");
		return;
	}
	open->content_type = axis_preview_content_type(g_strcmp0(trial->container, "mp4") == 0 ?
		"mov,mp4,m4a,3gp,3g2,mj2" : "matroska,webm", trial->trial_name, g_strcmp0(trial->kind, "video") == 0);
}

/* A file an import lists: opened by the import module, as the import opens
 * it, and answered like any other. */
static void
open_import_file(Open *open)
{
	AxisWebPreview *self = open->owner;
	g_autoptr(AxisImportPlayInfo) info = NULL;
	g_autoptr(GError) error = NULL;
	gint fd = -1;

	if (self->import == NULL) {
		refuse(open, 404, "Not found", "There is nothing at this address.");
		return;
	}
	if (!axis_import_play_open(self->import, open->id, open->position, TRUE, &info, &fd, &open->st, &error)) {
		open->error = g_steal_pointer(&error);
		return;
	}
	switch (info->status) {
	case AXIS_IMPORT_PLAY_OK:
		open->fd = fd;
		open->content_type = axis_preview_content_type(NULL, info->name, TRUE);
		return;
	case AXIS_IMPORT_PLAY_NO_SUCH:
		refuse(open, 404, "Not found", "There is no such file in this import.");
		return;
	case AXIS_IMPORT_PLAY_GONE:
		refuse(open, 404, GONE_HEADING, "");
		break;
	case AXIS_IMPORT_PLAY_CHANGED:
		refuse(open, 409, "The file has changed", "");
		break;
	case AXIS_IMPORT_PLAY_AWAY:
		refuse(open, 503, AWAY_HEADING, "");
		break;
	default:
		refuse(open, 403, NOT_PLAYED, "");
		break;
	}
	open->message_owned = g_strdup(info->message != NULL ? info->message : "Axis does not play this file.");
	open->message = open->message_owned;
}

gboolean
axis_web_preview_qualifies(
	AxisWebPreview *self,
	gboolean        trial,
	gint64          id,
	GError        **error
){
	/* The same rule as the first steps of open_file() and open_trial(): the
	 * record, and for a file its kind. */
	if (trial) {
		g_autoptr(AxisConversionTrialFile) kept = NULL;

		if (self->conversions == NULL)
			return FALSE;
		if (!axis_conversions_trial_file(self->conversions, id, &kept, error))
			return FALSE;
		return kept != NULL;
	} else {
		g_autoptr(AxisFileView) view = NULL;
		g_autoptr(GError) failure = NULL;

		if (!axis_probe_get_file_view(self->probe, id, &view, &failure)) {
			if (g_error_matches(failure, AXIS_PROBE_ERROR, AXIS_PROBE_ERROR_NOT_FOUND))
				return FALSE;
			g_propagate_error(error, g_steal_pointer(&failure));
			return FALSE;
		}
		return g_strcmp0(view->kind, "video") == 0 || g_strcmp0(view->kind, "audio") == 0;
	}
}

static void
open_thread(
	GTask        *task,
	gpointer      source,
	gpointer      task_data,
	GCancellable *cancellable
){
	Open *open = task_data;

	if (open->resolve != NULL)
		open_attachment(open);
	else if (open->position >= 0)
		open_import_file(open);
	else if (open->trial)
		open_trial(open);
	else
		open_file(open);
	g_task_return_boolean(task, TRUE);
}

/* The head of a file's answer, on the paused message, and the answer. */
static void
answer(Open *open)
{
	AxisWebPreview *self = open->owner;
	SoupServerMessage *message = htmx_request_get_message(open->request);
	SoupMessageHeaders *in = soup_server_message_get_request_headers(message);
	SoupMessageHeaders *out = soup_server_message_get_response_headers(message);
	g_autoptr(HtmxResponse) streaming = NULL;
	g_autoptr(GDateTime) modified = g_date_time_new_from_unix_utc(open->st.st_mtime);
	g_autofree gchar *last_modified = modified != NULL ? soup_date_time_to_string(modified, SOUP_DATE_HTTP) : NULL;
	g_autofree gchar *etag = g_strdup_printf("\"%" G_GINT64_MODIFIER "x-%" G_GINT64_MODIFIER "x-%"
		G_GINT64_MODIFIER "x-%lx\"", (gint64)open->st.st_ino, (gint64)open->st.st_size, (gint64)open->st.st_mtime,
		(glong)open->st.st_mtim.tv_nsec);
	guint64 size = (guint64)open->st.st_size;
	guint64 first = 0;
	guint64 last = 0;
	AxisPreviewRange range = AXIS_PREVIEW_RANGE_WHOLE;
	guint status = 200;
	Stream *stream;

	if (axis_preview_if_range_holds(soup_message_headers_get_one(in, "If-Range"), etag))
		range = axis_preview_range_parse(soup_message_headers_get_list(in, "Range"), size, &first, &last);

	if (range == AXIS_PREVIEW_RANGE_UNSATISFIABLE) {
		g_autoptr(HtmxResponse) refused = htmx_response_new();
		g_autofree gchar *unsatisfied = g_strdup_printf("bytes */%" G_GUINT64_FORMAT, size);

		give_back(self, open->until != 0);
		htmx_response_set_status(refused, 416);
		htmx_response_set_content_type(refused, "text/plain; charset=utf-8");
		htmx_response_add_header(refused, "Accept-Ranges", "bytes");
		htmx_response_add_header(refused, "Content-Range", unsatisfied);
		htmx_response_complete(open->deferred, refused);
		return;
	}
	if (range == AXIS_PREVIEW_RANGE_PART) {
		g_autofree gchar *content_range = g_strdup_printf("bytes %" G_GUINT64_FORMAT "-%" G_GUINT64_FORMAT "/%"
			G_GUINT64_FORMAT, first, last, size);

		status = 206;
		soup_message_headers_replace(out, "Content-Range", content_range);
	} else {
		first = 0;
		last = size > 0 ? size - 1 : 0;
	}

	soup_server_message_set_status(message, status, NULL);
	axis_web_replace_security_headers(out);
	/* An attachment's two headers after the security headers, which replace
	 * theirs: appended, so that both policies reach the browser. */
	if (open->disposition != NULL) {
		soup_message_headers_append(out, "Content-Disposition", open->disposition);
		soup_message_headers_append(out, "Content-Security-Policy", AXIS_WEB_PREVIEW_SANDBOX_CSP);
	}
	soup_message_headers_set_content_type(out, open->content_type, NULL);
	soup_message_headers_replace(out, "Accept-Ranges", "bytes");
	soup_message_headers_replace(out, "ETag", etag);
	if (last_modified != NULL)
		soup_message_headers_replace(out, "Last-Modified", last_modified);
	soup_message_headers_set_content_length(out, size > 0 ? (goffset)(last - first + 1) : 0);
	soup_message_body_set_accumulate(soup_server_message_get_response_body(message), FALSE);
	streaming = htmx_response_new_streaming();
	htmx_response_set_status(streaming, status);

	/* HEAD, and an empty file: the head is all. */
	if (htmx_request_get_method(open->request) == HTMX_METHOD_HEAD || size == 0) {
		give_back(self, open->until != 0);
		htmx_response_complete(open->deferred, streaming);
		return;
	}

	stream = g_new0(Stream, 1);
	stream->refs = 1;	/* the live set's */
	stream->owner = axis_web_preview_ref(self);
	stream->message = g_object_ref(message);
	stream->fd = open->fd;
	open->fd = -1;
	stream->next = first;
	stream->end = last + 1;
	stream->last_progress_us = g_get_monotonic_time();
	stream->link = open->until != 0;
	stream->until = open->until;
	stream->wrote_id = g_signal_connect(message, "wrote-chunk", G_CALLBACK(on_wrote_chunk), stream);
	stream->finished_id = g_signal_connect(message, "finished", G_CALLBACK(on_ended), stream);
	stream->disconnected_id = g_signal_connect(message, "disconnected", G_CALLBACK(on_ended), stream);
	g_hash_table_add(self->live, stream);
	if (self->tick_id == 0)
		self->tick_id = g_timeout_add(self->tick_ms, on_tick, self);

	start_read(stream);
	/* The message goes on (htmx-glib unpauses it); with nothing to write
	 * yet, libsoup pauses it again until the first piece is there. */
	htmx_response_complete(open->deferred, streaming);
}

static void
open_done(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Open *open = user_data;
	AxisWebPreview *self = open->owner;
	gboolean gone = g_cancellable_is_cancelled(htmx_response_get_cancellable(open->deferred));

	self->opening--;
	if (open->error != NULL) {
		/* Answered without logging the request's path: for a link the path
		 * is the link, a credential.  The line here names the kind and the
		 * number instead. */
		g_autoptr(HtmxResponse) failed = axis_web_error_respond(open->request, 500, "Something went wrong",
			"Axis could not complete the request. Try again; if it fails again, the reason is in the Axis log.");

		give_back(self, open->until != 0);
		g_warning("preview: %s %" G_GINT64_FORMAT " could not be played: %s", open->resolve != NULL ? "attachment" :
			open->position >= 0 ? "import" : open->trial ? "trial" : "file", open->id, open->error->message);
		htmx_response_complete(open->deferred, failed);
	} else if (open->fd < 0) {
		g_autoptr(HtmxResponse) refused = refusal(open->request, open->status, open->heading, open->message,
			open->retry);

		give_back(self, open->until != 0);
		htmx_response_complete(open->deferred, refused);
	} else if (gone || self->stopping) {
		g_autoptr(HtmxResponse) refused = stopping(open->request);

		/* The client went away while the file was opened (nothing is
		 * written), or Axis is stopping. */
		give_back(self, open->until != 0);
		htmx_response_complete(open->deferred, refused);
	} else {
		answer(open);
	}
	open_free(open);
}

/* The places answers through links may take: two are left for an
 * administrator's session, so that whoever holds a link cannot lock the
 * administrator out of the player (one place at least, when the cap is
 * small). */
static guint
link_places(AxisWebPreview *self)
{
	return self->max_streams > LINK_RESERVED + 1 ? self->max_streams - LINK_RESERVED : 1;
}

/* Takes a place under the cap and opens the file on a thread; @until is a
 * link's end, or 0 when an administrator asked. */
static HtmxResponse *
serve_at(
	AxisWebPreview *self,
	HtmxRequest    *request,
	gboolean        trial,
	gint64          id,
	gint            position,
	gint64          until
){
	g_autoptr(GTask) task = NULL;
	Open *open;

	if (self->stopping)
		return stopping(request);
	if (htmx_request_get_message(request) == NULL)
		return not_found(request);
	if (self->busy >= self->max_streams || (until != 0 && self->link_busy >= link_places(self)))
		return too_many(request);

	open = g_new0(Open, 1);
	open->owner = axis_web_preview_ref(self);
	open->request = g_object_ref(request);
	open->deferred = htmx_response_new_deferred();
	open->trial = trial;
	open->id = id;
	open->position = position;
	open->until = until;
	open->fd = -1;
	self->busy++;
	if (until != 0)
		self->link_busy++;
	self->opening++;

	task = g_task_new(NULL, NULL, open_done, open);
	g_task_set_task_data(task, open, NULL);
	g_task_run_in_thread(task, open_thread);
	return g_object_ref(open->deferred);
}

HtmxResponse *
axis_web_preview_serve_attachment(
	AxisWebPreview            *self,
	HtmxRequest               *request,
	AxisWebPreviewResolveFunc  resolve,
	gpointer                   data,
	GDestroyNotify             free_data
){
	g_autoptr(GTask) task = NULL;
	Open *open;

	g_return_val_if_fail(resolve != NULL, NULL);

	if (self->stopping || htmx_request_get_message(request) == NULL ||
	    self->busy >= self->max_streams) {
		if (free_data != NULL)
			free_data(data);
		if (self->stopping)
			return stopping(request);
		if (htmx_request_get_message(request) == NULL)
			return not_found(request);
		return refusal(request, 503, "Too many files being sent", "Axis is already sending as many files as it "
			"allows at once. Wait a few seconds and try again.", TRUE);
	}

	open = g_new0(Open, 1);
	open->owner = axis_web_preview_ref(self);
	open->request = g_object_ref(request);
	open->deferred = htmx_response_new_deferred();
	open->position = -1;
	open->fd = -1;
	open->resolve = resolve;
	open->resolve_data = data;
	open->resolve_free = free_data;
	self->busy++;
	self->opening++;

	task = g_task_new(NULL, NULL, open_done, open);
	g_task_set_task_data(task, open, NULL);
	g_task_run_in_thread(task, open_thread);
	return g_object_ref(open->deferred);
}

/* A library file or a trial: no position. */
static HtmxResponse *
serve(
	AxisWebPreview *self,
	HtmxRequest    *request,
	gboolean        trial,
	gint64          id,
	gint64          until
){
	return serve_at(self, request, trial, id, -1, until);
}

/* ── Routes ─────────────────────────────────────────────────────── */

static HtmxResponse *
handle_file(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);

	if (id <= 0)
		return not_found(request);
	return serve(user_data, request, FALSE, id, 0);
}

static HtmxResponse *
handle_trial(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);

	if (id <= 0)
		return not_found(request);
	return serve(user_data, request, TRUE, id, 0);
}

gboolean
axis_web_preview_param_position(
	GHashTable *params,
	gint       *position
){
	const gchar *text = params != NULL ? g_hash_table_lookup(params, "position") : NULL;
	gint value = 0;
	const gchar *p;

	if (text == NULL || text[0] == '\0' || strlen(text) > 6 || (text[0] == '0' && text[1] != '\0'))
		return FALSE;
	for (p = text; *p != '\0'; p++) {
		if (*p < '0' || *p > '9')
			return FALSE;
		value = value * 10 + (*p - '0');
	}
	*position = value;
	return TRUE;
}

/* A file an import lists, by the import's number and the file's position. */
static HtmxResponse *
handle_import_file(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);
	gint position = 0;

	if (id <= 0 || !axis_web_preview_param_position(params, &position))
		return not_found(request);
	return serve_at(user_data, request, FALSE, id, position, 0);
}

/* A link for a media player: its signature first, then its end, then the
 * file as for an administrator.  Nothing of the request but the link's
 * text is looked at. */
static HtmxResponse *
serve_link(
	AxisWebPreview *self,
	HtmxRequest    *request,
	GHashTable     *params,
	gboolean        trial
){
	const gchar *text = params != NULL ? g_hash_table_lookup(params, "token") : NULL;
	g_autofree gchar *expected = NULL;
	const gchar *mac = NULL;
	const AxisAuthState *state = axis_web_auth_state(request);
	AxisWebAuth *auth = axis_web_auth_from_request(request);
	gint64 id = 0;
	gint64 until = 0;
	gint64 now;

	/* Nobody at the request portal's addresses plays a file: it is where
	 * strangers' requests come from, and a link is no business of theirs.
	 * The same rule, and the same inputs, as for a login. */
	if (state != NULL && auth != NULL &&
	    axis_web_auth_portal_bars_login(auth, state->peer_address, state->client_address, state->forwarded_for,
	                                    "playing a file through a link"))
		return not_found(request);
	if (!axis_preview_link_parse(text, &id, &until, &mac))
		return not_found(request);
	expected = link_mac(self, trial, id, until);
	if (!axis_secret_equal(mac, expected))
		return not_found(request);
	now = axis_web_preview_now_s(self);
	if (until > now + AXIS_WEB_PREVIEW_LINK_S + LINK_SLACK_S)
		return not_found(request);
	if (until < now)
		return refusal(request, 410, "This link has ended", "A link for a media player works for 4 hours. Make "
			"a new one on the file's page in Axis.", FALSE);
	return serve(self, request, trial, id, until);
}

static HtmxResponse *
handle_file_link(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return serve_link(user_data, request, params, FALSE);
}

static HtmxResponse *
handle_trial_link(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return serve_link(user_data, request, params, TRUE);
}

static HtmxResponse *
handle_make_file_link(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);

	if (id <= 0)
		return not_found(request);
	return axis_web_preview_link_page(user_data, request, FALSE, id);
}

static HtmxResponse *
handle_make_trial_link(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);

	if (id <= 0)
		return not_found(request);
	return axis_web_preview_link_page(user_data, request, TRUE, id);
}

void
axis_web_preview_register_files(
	AxisWebPreview *self,
	AxisWeb        *web
){
	g_return_if_fail(self != NULL);

	axis_web_route_full(web, HTMX_METHOD_GET, "/library/file/:id/play", AXIS_WEB_ROUTE_ADMIN, handle_file, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/library/file/:id/play-link", AXIS_WEB_ROUTE_ADMIN,
		handle_make_file_link, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_WEB_PREVIEW_LINK_PREFIX "file/:token", AXIS_WEB_ROUTE_PUBLIC,
		handle_file_link, self);
}

void
axis_web_preview_register_imports(
	AxisWebPreview *self,
	AxisWeb        *web
){
	g_return_if_fail(self != NULL);

	axis_web_route_full(web, HTMX_METHOD_GET, "/imports/:id/files/:position/stream", AXIS_WEB_ROUTE_ADMIN,
		handle_import_file, self);
}

void
axis_web_preview_register_trials(
	AxisWebPreview *self,
	AxisWeb        *web
){
	g_return_if_fail(self != NULL);

	axis_web_route_full(web, HTMX_METHOD_GET, "/conversions/:id/play", AXIS_WEB_ROUTE_ADMIN, handle_trial, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/:id/play-link", AXIS_WEB_ROUTE_ADMIN,
		handle_make_trial_link, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_WEB_PREVIEW_LINK_PREFIX "trial/:token", AXIS_WEB_ROUTE_PUBLIC,
		handle_trial_link, self);
}

/* ── Stopping ───────────────────────────────────────────────────── */

void
axis_web_preview_stop(AxisWebPreview *self)
{
	g_autoptr(GPtrArray) streams = NULL;
	GHashTableIter iter;
	gpointer key;
	gint64 deadline;
	guint i;

	if (self == NULL)
		return;

	self->stopping = TRUE;
	streams = g_ptr_array_new();
	g_hash_table_iter_init(&iter, self->live);
	while (g_hash_table_iter_next(&iter, &key, NULL))
		g_ptr_array_add(streams, stream_ref(key));
	for (i = 0; i < streams->len; i++) {
		Stream *stream = g_ptr_array_index(streams, i);

		stream_drop(stream);
		stream_unref(stream);
	}
	/* The openings hold the database and a guard: they are awaited (their
	 * work has the storage's deadlines).  A read on a disk that hangs may
	 * never come back; it holds only its piece and its descriptor. */
	while (self->opening > 0)
		g_main_context_iteration(NULL, TRUE);
	deadline = g_get_monotonic_time() + STOP_READS_US;
	while (self->reads > 0 && g_get_monotonic_time() < deadline) {
		if (!g_main_context_iteration(NULL, FALSE))
			g_usleep(10000);
	}
}
