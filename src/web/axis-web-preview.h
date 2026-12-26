/*
 * axis-web-preview.h - playing a file, or a trial's converted file, in the
 * browser or in a media player: a file handler with byte ranges, links for
 * a media player, and the Play cards
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The routes (registered by the module whose pages show them, so that they
 * are switched with it):
 *
 *   GET  /library/file/:id/play        an indexed video or audio file's
 *                                      bytes (the probe module's)
 *   POST /library/file/:id/play-link   a link for a media player to it
 *   GET  /play/file/:token             that link: no session
 *   GET  /conversions/:id/play         a kept trial's converted file (the
 *                                      conversions module's)
 *   POST /conversions/:id/play-link    a link for a media player to it
 *   GET  /play/trial/:token            that link: no session
 *
 * What is served is named by a database identifier, never by a path in the
 * request.  The path comes from the database and is opened beneath the
 * proven top of its volume: a library file through its library folder with
 * axis_storage_open_file_beneath(), a trial through the work area with
 * axis_conversions_open_trial_file(); no link is followed, nothing on
 * another filesystem or mount is opened, and only a regular file is sent.
 *
 * Who: the first two routes of each kind are an administrator's
 * (AXIS_WEB_ROUTE_ADMIN, the main listener's session; a POST with the CSRF
 * token).  A link for a media player is "<id>.<until>.<signature>" under
 * AXIS_WEB_PREVIEW_LINK_PREFIX, the signature a keyed BLAKE2b (32 bytes) of
 * the kind ("file" or "trial"), the identifier and the end, under a key
 * made at random when this object is made and kept in memory only, so a
 * restart ends every link.  It is compared in constant time.  A link works
 * for AXIS_WEB_PREVIEW_LINK_S from when it was made, for GET and HEAD of
 * that one file, without a cookie; a session counts for nothing there.
 * The routes are on the main listener only: the portal API and the worker
 * API have routers of their own.
 *
 * The answer: Accept-Ranges, the content type of the container, the length,
 * an entity tag and Last-Modified (If-Range is honoured), and the shell's
 * security headers with "no-store".  One range ("bytes=a-b", "a-", "-n")
 * is 206 with Content-Range; a range with no byte in the file is 416 with
 * "Content-Range: bytes * / size" (without the spaces); several ranges, or a
 * Range header that is not read, get the whole file with 200.  HEAD gets
 * the same head and no body.
 *
 * The body is never read whole into memory, and the main loop never waits
 * for the disk or the client: opening runs on a thread, the file is read in
 * pieces of AXIS_WEB_PREVIEW_CHUNK_BYTES on a thread (pread, at most one
 * piece in flight and two queued for each answer), and each piece is handed
 * to libsoup, which writes it as the client takes it ("wrote-chunk" asks
 * for the next).  When the client goes away libsoup ends the message and
 * no more is read; a client that takes nothing for AXIS_WEB_PREVIEW_STALL_S
 * while a piece waits for it is cut off.  At most
 * AXIS_WEB_PREVIEW_MAX_STREAMS answers are being opened or sent at once;
 * beyond that a request is answered 503 with Retry-After.
 *
 * Nothing is converted or remuxed, and no script is involved: whether a
 * browser plays a file is the browser's affair, which the cards say.
 *
 * Main loop only, but for axis_web_preview_trial_collect().
 */

#ifndef AXIS_WEB_PREVIEW_H
#define AXIS_WEB_PREVIEW_H

#include <glib.h>
#include <sys/stat.h>
#include <htmx-glib.h>

#include "import/axis-import.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage.h"
#include "transcode/axis-conversion.h"
#include "web/axis-web.h"

G_BEGIN_DECLS

/* The links for a media player: the only paths under it that answer are
 * the two GET routes above, without a session (web/axis-web-auth.c). */
#define AXIS_WEB_PREVIEW_LINK_PREFIX   "/play/"

#define AXIS_WEB_PREVIEW_MAX_STREAMS   8
#define AXIS_WEB_PREVIEW_RETRY_S       5
#define AXIS_WEB_PREVIEW_CHUNK_BYTES   (256 * 1024)
#define AXIS_WEB_PREVIEW_STALL_S       120
#define AXIS_WEB_PREVIEW_LINK_S        (4 * 3600)

typedef struct _AxisWebPreview AxisWebPreview;

/**
 * AxisWebPreviewOptions:
 *
 * Every field left 0 takes its default (tests make them small).
 */
typedef struct
{
	guint max_streams;
	guint chunk_bytes;
	guint stall_ms;
	guint tick_ms;	/* how often stalled clients are looked for */
} AxisWebPreviewOptions;

/**
 * axis_web_preview_new:
 * @storage: (transfer none): referenced
 * @probe: (transfer none): referenced, for the files' records
 * @conversions: (nullable) (transfer none): referenced, for the trials;
 *   %NULL serves none
 * @options: (nullable): the limits
 *
 * Returns: (transfer full): the object; call axis_web_preview_stop()
 *   before the storage and the pool go
 */
AxisWebPreview *
axis_web_preview_new(
	AxisStorage                 *storage,
	AxisProbe                   *probe,
	AxisConversions             *conversions,
	const AxisWebPreviewOptions *options
);

AxisWebPreview *
axis_web_preview_ref(AxisWebPreview *self);

void
axis_web_preview_unref(AxisWebPreview *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisWebPreview, axis_web_preview_unref)

/* Refuses new requests, cuts off every answer being sent, and waits
 * (running the default main context) for the openings in flight and,
 * for a while, for the reads in flight. */
void
axis_web_preview_stop(AxisWebPreview *self);

/* The routes of the library's files (from the probe module's
 * register_routes) and of the trials (from the conversions module's). */
void
axis_web_preview_register_files(
	AxisWebPreview *self,
	AxisWeb        *web
);

void
axis_web_preview_register_trials(
	AxisWebPreview *self,
	AxisWeb        *web
);

/* The files of imports: GET /imports/:id/files/:position/stream, an
 * administrator's.  The file is the one the import lists at that position,
 * opened as the import opens it (axis_import_play_open(): no link followed,
 * the file as the import read it), and answered by the same code as the
 * others, under the same cap.  No link for a media player is made for it.
 * The page that holds the player is the imports module's.  The import is
 * referenced. */
void
axis_web_preview_set_import(
	AxisWebPreview *self,
	AxisImport     *import
);

void
axis_web_preview_register_imports(
	AxisWebPreview *self,
	AxisWeb        *web
);

/* The route's ":position" as a file's position in its import (digits only,
 * no leading zero, at most 6 digits); %FALSE for anything else. */
gboolean
axis_web_preview_param_position(
	GHashTable *params,
	gint       *position
);

/**
 * axis_web_preview_file_card:
 * @view: the file as the file page read it
 *
 * The file page's card "Play" (id file-play), for an administrator and a
 * video or audio file that the last scan found; %NULL otherwise.  No I/O.
 *
 * Returns: (transfer full) (nullable): the card
 */
HtmxNode *
axis_web_preview_file_card(
	AxisWebPreview     *self,
	HtmxRequest        *request,
	const AxisFileView *view
);

/**
 * axis_web_preview_import_player:
 * @info: the file of an import, as axis_import_play_open() read it, with a
 *   status of %AXIS_IMPORT_PLAY_OK
 *
 * What the import's player page shows for a file Axis can open: what a
 * browser probably makes of it (from what the import read; a link for a
 * media player is not offered, so the note says to open the file in a
 * player), the player, and a line of help.  No I/O.
 *
 * Returns: (transfer full): the block
 */
HtmxNode *
axis_web_preview_import_player(const AxisImportPlayInfo *info);

typedef struct _AxisWebPreviewTrial AxisWebPreviewTrial;

/* What a conversion's card "Play the original and the trial" shows, read on
 * the page's worker thread (blocking: the database); %NULL when the
 * conversion has no kept trial file. */
AxisWebPreviewTrial *
axis_web_preview_trial_collect(
	AxisWebPreview *self,
	gint64          conversion_id
);

void
axis_web_preview_trial_free(AxisWebPreviewTrial *trial);

/* That card (id conversion-play), for an administrator; %NULL otherwise.
 * No I/O. */
HtmxNode *
axis_web_preview_trial_card(
	AxisWebPreview            *self,
	HtmxRequest               *request,
	const AxisWebPreviewTrial *trial
);

/* ── A track's player (the Music module's album page) ────────────── */

/**
 * AxisWebPreviewAudio:
 * @file_id: the library file
 * @type: the type of its format, for the <source> (never sniffed:
 *   "audio/flac", "audio/mpeg", "audio/ogg; codecs=opus", ...)
 * @note: (nullable): what most browsers make of it, in words, when they
 *   probably cannot play it (or when only some can)
 * @plays: whether a player is offered: %FALSE when most browsers are
 *   believed not to play it (APE, WavPack, WMA, DSD; ALAC outside Safari
 *   still gets a player, since Safari plays it)
 * @src: where the file is played from (the file handler's address)
 * @link_action: the POST that makes its link for a media player
 */
typedef struct
{
	gint64    file_id;
	gchar    *type;
	gchar    *note;
	gboolean  plays;
	gchar    *src;
	gchar    *link_action;
} AxisWebPreviewAudio;

/**
 * axis_web_preview_audio_collect:
 * @file_id: a library file
 * @name: its name beneath its library folder, for its extension
 * @codec: (nullable): the codec the caller knows, used while the probe has
 *   not read the file
 *
 * What a browser probably makes of the file, from what the probe holds
 * (and without knowing the browser).  Blocks on the database: not for the
 * main loop.
 *
 * Returns: (transfer full) (nullable): %NULL when the file is not a
 *   present audio or video file
 */
AxisWebPreviewAudio *
axis_web_preview_audio_collect(
	AxisWebPreview *self,
	gint64          file_id,
	const gchar    *name,
	const gchar    *codec
);

void
axis_web_preview_audio_free(AxisWebPreviewAudio *audio);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisWebPreviewAudio, axis_web_preview_audio_free)

/**
 * axis_web_preview_audio_player:
 * @id: (nullable): the element's id
 * @autoplay: whether it starts by itself once it is there
 *
 * `<audio controls preload="none">` with one `<source>` of the file's play
 * address and its type, and, for a browser that shows no player, words
 * and the address.  No I/O.
 *
 * Returns: (transfer full): the element
 */
HtmxNode *
axis_web_preview_audio_player(
	const AxisWebPreviewAudio *audio,
	const gchar               *id,
	gboolean                   autoplay
);

/* The small form "Make a link for a media player" for the file (an
 * administrator's), or %NULL for anyone else.  No I/O. */
HtmxNode *
axis_web_preview_audio_link_form(
	HtmxRequest               *request,
	const AxisWebPreviewAudio *audio
);

/**
 * axis_web_preview_play_address:
 * @file_id: a file that the caller found present
 *
 * A new link for a media player to the file, in the form a player opens:
 * the scheme and the host the browser used, then the link's path, which
 * ends as a file's play link does (%AXIS_WEB_PREVIEW_LINK_S from now).
 *
 * Returns: (transfer full) (nullable): %NULL when the host cannot be
 *   written into an address
 */
gchar *
axis_web_preview_play_address(
	AxisWebPreview *self,
	HtmxRequest    *request,
	gint64          file_id
);

/* ── Attachments (a book's Download) ──────────────────────────── */

/* The second policy of an answer that carries a file's bytes: appended
 * after the security headers, so that both reach the browser. */
#define AXIS_WEB_PREVIEW_SANDBOX_CSP "default-src 'none'; sandbox"

/**
 * AxisWebPreviewAttachment:
 * @file_id: the library file to send
 * @name: (nullable): the name the browser saves it under (any text: it is
 *   written in HTTP's form by axis_web_preview_disposition())
 * @content_type: (nullable): its type (static)
 * @status: when @file_id is 0, the refusal's status
 * @heading: (nullable): the refusal's heading (static)
 * @message: (nullable): the refusal's one sentence (static)
 * @fd: a file the resolver opened itself, read only, which the preview
 *   then owns and sends instead of @file_id (an EPUB copy that Axis made,
 *   opened beneath its volume's .axis-converted); -1 or 0 when not set
 * @st: @fd's fstat(), when @fd is set
 *
 * What an attachment's resolver decided, on the preview's thread.
 */
typedef struct
{
	gint64       file_id;
	gchar       *name;
	const gchar *content_type;
	guint        status;
	const gchar *heading;
	const gchar *message;
	gint         fd;
	struct stat  st;
} AxisWebPreviewAttachment;

/* Runs on the preview's thread before the file is opened: which file, or
 * the refusal; %FALSE with @error for an unexpected failure. */
typedef gboolean (*AxisWebPreviewResolveFunc) (gpointer                  data,
                                               AxisWebPreviewAttachment *attachment,
                                               GError                  **error);

/**
 * axis_web_preview_serve_attachment:
 * @resolve: decides the file on the preview's thread
 * @data: (transfer full): for @resolve, freed with @free_data
 *
 * A file as an attachment: opened as a library file is (its library
 * folder, then the path beneath its volume's proven top), with byte
 * ranges, under the preview's cap of %AXIS_WEB_PREVIEW_MAX_STREAMS, and
 * with `Content-Disposition: attachment` and the second policy
 * %AXIS_WEB_PREVIEW_SANDBOX_CSP appended after the security headers on the
 * 200, the 206 and the HEAD answer.  Any kind of file: the caller decided.
 *
 * Returns: (transfer full): the answer, deferred
 */
HtmxResponse *
axis_web_preview_serve_attachment(
	AxisWebPreview            *self,
	HtmxRequest               *request,
	AxisWebPreviewResolveFunc  resolve,
	gpointer                   data,
	GDestroyNotify             free_data
);

/**
 * axis_web_preview_disposition:
 * @name: (nullable): any text
 *
 * `attachment; filename="<ascii>"; filename*=UTF-8''<percent-encoded>`:
 * HTTP's form (RFC 6266, section 4.3; RFC 8187), one `filename` and one
 * `filename*`, no continuations.  The two names are made as for a message
 * (books' design.md, section 6c, "The message"): the name cut to 120
 * characters on a character boundary, its extension kept; the ASCII name
 * with letters, digits, space, `.`, `-`, `_`, `(` and `)` kept and every
 * other character written as `_`, at most 60 characters before the
 * extension; the UTF-8 name with every byte but a letter, a digit, `.`, `-`
 * and `_` percent-encoded.  A name that is not valid UTF-8, or empty, is
 * "book".
 *
 * Returns: (transfer full): the header's value
 */
gchar *
axis_web_preview_disposition(const gchar *name);

/* ── For tests ────────────────────────────────────────────────── */

/* The answers being opened or sent now (what the cap counts). */
guint
axis_web_preview_get_n_busy(AxisWebPreview *self);

/* Moves the links' clock by @offset_s. */
void
axis_web_preview_set_time_offset(
	AxisWebPreview *self,
	gint64          offset_s
);

/* The path of a link for a media player to the file (or, with @trial, the
 * conversion's trial file) @id, ending at @until (seconds since 1970). */
gchar *
axis_web_preview_link_path(
	AxisWebPreview *self,
	gboolean        trial,
	gint64          id,
	gint64          until
);

G_END_DECLS

#endif /* AXIS_WEB_PREVIEW_H */
