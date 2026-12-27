/*
 * axis-probe-sniff.h - the demuxer ffprobe is told to use for a file that
 * starts with an ID3v2 tag
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * ffmpeg guesses a file's container from its first megabyte, and skips an
 * ID3v2 tag at the start of it to do so.  A tag that fills most of that
 * megabyte (a large cover picture) leaves it a few hundred bytes of audio
 * to guess from, and its guess can be wrong: an MP3 taken for raw H.263
 * video, which the whitelist refuses, so that a file that plays everywhere
 * is recorded as unreadable; or a guess that lands on one of the raw video
 * streams the whitelist allows, recorded as read, with nonsense in it (an
 * ordinary MP3 of ffmpeg's own at 192 kbit/s, taken for raw VVC with no
 * sound).  So Axis looks past the tag itself and, when what follows
 * is unmistakably MPEG audio, FLAC or ADTS AAC, names the demuxer, as
 * ffmpeg would have named it had it seen enough.  Anything else is left to
 * ffprobe's guess, as before.
 */

#ifndef AXIS_PROBE_SNIFF_H
#define AXIS_PROBE_SNIFF_H

#include <glib.h>

G_BEGIN_DECLS

/* The bounds of the look, whatever the file's bytes say.  A tag's size
 * field is only ever added to an offset (it is at most 256 MiB, the
 * largest a syncsafe size can say) and checked against the file's size; no
 * memory is allocated: the one buffer is on the stack. */

/* ID3v2 tags in a row that are looked past (a tagger may write a new tag in
 * front of an old one); a file with more is left to ffprobe's guess. */
#define AXIS_PROBE_SNIFF_TAGS_MAX      4
/* The bytes of one read, and of the buffer.  It is also how far zero
 * padding after a tag is looked through (some taggers leave padding that
 * the tag's size does not count): a run of zeros that fills the block read
 * at the tag's end, or that reaches the end of the file, forces nothing. */
#define AXIS_PROBE_SNIFF_BLOCK         4096
/* The reads in all: a block at the start of the file; after each tag a
 * block at its end and, when its padding left fewer than
 * AXIS_PROBE_SNIFF_HEAD bytes of that block, a block from the first byte
 * after the padding; and the header of the frame that should follow the
 * first one.  At most 10 reads of 4 KiB. */
#define AXIS_PROBE_SNIFF_READS_MAX     (1 + 2 * AXIS_PROBE_SNIFF_TAGS_MAX + 1)
/* The bytes looked at in one place: an ID3v2 header (10), "fLaC" and its
 * first block's header (8), an ADTS header (7), an MPEG audio one (4). */
#define AXIS_PROBE_SNIFF_HEAD          16

/**
 * AxisProbeSniffRead:
 * @data: the reader's own
 * @buffer: (out caller-allocates): where the bytes go
 * @length: how many are asked for, at most %AXIS_PROBE_SNIFF_BLOCK
 * @offset: from where in the file
 *
 * Reads as pread() does.
 *
 * Returns: the bytes read, fewer at the end of the file, -1 on an error
 */
typedef gssize (*AxisProbeSniffRead)(
	gpointer  data,
	guint8   *buffer,
	gsize     length,
	gint64    offset
);

/**
 * axis_probe_sniff_read:
 * @read: how the file is read
 * @data: for @read
 * @size: the file's size in bytes
 *
 * The rule.  The file must start with a valid ID3v2 header ("ID3", version
 * 2, 3 or 4, only the flags its version defines, a syncsafe size; version
 * 4's footer flag adds the footer), and the tag must end within the file.
 * After at most %AXIS_PROBE_SNIFF_TAGS_MAX such tags in a row, and less than
 * a block of zero padding after each, the first bytes that are not zero
 * decide:
 *
 *  - an MPEG audio frame header (sync, a defined version, layer, bit rate
 *    other than free and sample rate, an emphasis that is not reserved),
 *    and another one of the same version, layer and sample rate where the
 *    first frame's length says the next frame starts: "mp3";
 *  - "fLaC" followed by the header of a STREAMINFO block of 34 bytes:
 *    "flac";
 *  - an ADTS header (sync, layer 0, a defined sample rate, a frame length
 *    at least its own header), and another one with the same fixed header
 *    where the first frame's length says the next starts: "aac";
 *  - anything else, an error, or the end of the file: %NULL.
 *
 * At most %AXIS_PROBE_SNIFF_READS_MAX reads of at most
 * %AXIS_PROBE_SNIFF_BLOCK bytes each.
 *
 * Returns: (nullable): "mp3", "flac" or "aac", each on
 *   axis_probe_format_whitelist(); %NULL to let ffprobe guess
 */
const gchar *
axis_probe_sniff_read(
	AxisProbeSniffRead read,
	gpointer           data,
	gint64             size
);

/**
 * axis_probe_sniff_format:
 * @fd: the file, open for reading
 *
 * axis_probe_sniff_read() of the file, read with pread() through @fd
 * alone: never by name, and the descriptor's offset is left where it was.
 * %NULL for anything but a regular file.
 *
 * Returns: (nullable): the demuxer to name, or %NULL
 */
const gchar *
axis_probe_sniff_format(gint fd);

G_END_DECLS

#endif /* AXIS_PROBE_SNIFF_H */
