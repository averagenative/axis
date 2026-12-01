/*
 * axis-web-preview-parse.h - what playing a file in the browser reads from
 * a request and from the probe: the Range header, If-Range, the text of a
 * link for a media player, the content type of a container, and what a
 * browser can probably play
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * GLib only and free of I/O (tests/fuzz/fuzz-preview-range.c fuzzes the
 * two readers of outside input, the Range header and the link's text).
 * The handler that uses them is web/axis-web-preview.h.
 */

#ifndef AXIS_WEB_PREVIEW_PARSE_H
#define AXIS_WEB_PREVIEW_PARSE_H

#include <glib.h>

G_BEGIN_DECLS

/* A Range header longer than this is not read (the whole file is sent). */
#define AXIS_PREVIEW_RANGE_HEADER_MAX 1024

/**
 * AxisPreviewRange:
 * @AXIS_PREVIEW_RANGE_WHOLE: no Range header, or one that is ignored: another
 *   unit than bytes, a malformed one (a last position before the first, a
 *   number that is not one, anything after the ranges), more than one
 *   range, or one too long to read.  The whole file is sent with 200.
 * @AXIS_PREVIEW_RANGE_PART: one range with at least one byte in the file:
 *   206 with the bytes from *first to *last, both included.
 * @AXIS_PREVIEW_RANGE_UNSATISFIABLE: one range with no byte in the file (it
 *   starts at or after the end, it is a suffix of length 0, or the file is
 *   empty): 416.
 *
 * RFC 9110 section 14.  Several ranges are answered with the whole file (a
 * server may ignore a Range header), never with a multipart body: a
 * browser's player asks for one range at a time.
 */
typedef enum
{
	AXIS_PREVIEW_RANGE_WHOLE,
	AXIS_PREVIEW_RANGE_PART,
	AXIS_PREVIEW_RANGE_UNSATISFIABLE
} AxisPreviewRange;

/**
 * axis_preview_range_parse:
 * @header: (nullable): the Range header's value
 * @size: the file's size in bytes
 * @first: (out): the first byte, for %AXIS_PREVIEW_RANGE_PART
 * @last: (out): the last byte, for %AXIS_PREVIEW_RANGE_PART
 *
 * "bytes=a-b", "bytes=a-" and "bytes=-n" (the last n bytes), the unit in
 * any case, white space around the range.  A position beyond what 64 bits
 * hold is beyond the end of any file: a first position is then
 * unsatisfiable, a last position or a suffix reaches the end.
 * *@first and *@last are 0 unless the result is %AXIS_PREVIEW_RANGE_PART.
 */
AxisPreviewRange
axis_preview_range_parse(
	const gchar *header,
	guint64      size,
	guint64     *first,
	guint64     *last
);

/**
 * axis_preview_if_range_holds:
 * @if_range: (nullable): the If-Range header's value
 * @etag: the file's entity tag, as sent (quoted)
 *
 * Whether a Range header still applies: there is no If-Range, or it is the
 * file's strong entity tag as it is now.  A weak tag never does (RFC 9110
 * section 13.1.5), and neither does a date: a replacement is given the
 * original's modification time, so a date cannot tell the two files apart
 * (the whole file is sent then, which a server may do).
 */
gboolean
axis_preview_if_range_holds(
	const gchar *if_range,
	const gchar *etag
);

/* The text length of a link's signature (32 bytes, URL-safe base64 without
 * padding). */
#define AXIS_PREVIEW_LINK_MAC_LEN 43

/**
 * axis_preview_link_parse:
 * @text: the last part of a link's path, "<id>.<until>.<signature>"
 * @id: (out): the file's or the conversion's identifier, at least 1
 * @until: (out): when the link ends, in seconds since 1970, at least 1
 * @mac: (out): where the signature starts in @text
 *
 * Reads the text only; the signature is checked by the caller.  Both
 * numbers are 1 to 18 digits without a leading zero, the signature exactly
 * %AXIS_PREVIEW_LINK_MAC_LEN letters, digits, '-' or '_'.  Anything else is
 * refused, with the outputs left at 0 and %NULL.
 */
gboolean
axis_preview_link_parse(
	const gchar  *text,
	gint64       *id,
	gint64       *until,
	const gchar **mac
);

/**
 * axis_preview_content_type:
 * @container: (nullable): ffprobe's name of the container
 *   ("matroska,webm", "mov,mp4,m4a,3gp,3g2,mj2", ...)
 * @name: (nullable): the file's name, for its extension (and when the
 *   container is not known)
 * @has_video: whether the file has a picture
 *
 * Returns: (transfer none): the media type the file is sent as;
 *   "application/octet-stream" for anything not known
 */
const gchar *
axis_preview_content_type(
	const gchar *container,
	const gchar *name,
	gboolean     has_video
);

/**
 * AxisPreviewMedia:
 * @known: Axis has read the file (the probe succeeded)
 * @container: ffprobe's name of the container (nullable)
 * @name: the file's name, for its extension (nullable)
 * @has_video: it has a picture
 * @video_codec: ffprobe's name of the main picture's codec (nullable)
 * @bit_depth: the main picture's bits per sample, 0 when unknown
 * @audio_codec: ffprobe's name of the main sound's codec (nullable)
 * @no_link: the page has no link for a media player to offer (an import's
 *   file): the note says to open the file in a player from its place on the
 *   disk instead
 */
typedef struct
{
	gboolean     known;
	const gchar *container;
	const gchar *name;
	gboolean     has_video;
	const gchar *video_codec;
	gint         bit_depth;
	const gchar *audio_codec;
	gboolean     no_link;
} AxisPreviewMedia;

/**
 * axis_preview_playable_note:
 *
 * What to tell a person about a browser playing @media, from what the probe
 * holds and without knowing the browser: %NULL when most browsers can play
 * it (H.264 of 8 bits, VP8, VP9 or AV1 in MP4 or WebM, with AAC, MP3, Opus,
 * Vorbis, FLAC or PCM sound), else one or two plain sentences that say what
 * most browsers probably cannot play and point at the link for a media
 * player.  Codec names in the text are the probe's, as text.
 *
 * Returns: (transfer full) (nullable): the note
 */
gchar *
axis_preview_playable_note(const AxisPreviewMedia *media);

G_END_DECLS

#endif /* AXIS_WEB_PREVIEW_PARSE_H */
