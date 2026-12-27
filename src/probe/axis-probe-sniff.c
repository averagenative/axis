/*
 * axis-probe-sniff.c - what follows an ID3v2 tag at the start of a file
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "probe/axis-probe-sniff.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ── Reading ────────────────────────────────────────────────────── */

typedef struct
{
	AxisProbeSniffRead read;
	gpointer           data;
	gint64             size;
	guint              reads;
} Reader;

/* Up to @length bytes at @offset, never past the file's size: 0 at its
 * end, -1 on an error or past the bound of reads (which the rule's shape
 * already keeps to; this is the guard). */
static gssize
read_at(
	Reader *reader,
	guint8 *buffer,
	gsize   length,
	gint64  offset
){
	gssize got;

	if (offset < 0)
		return -1;
	if (offset >= reader->size)
		return 0;
	if (reader->reads >= AXIS_PROBE_SNIFF_READS_MAX)
		return -1;
	reader->reads++;
	length = (gsize)MIN((gint64)MIN(length, (gsize)AXIS_PROBE_SNIFF_BLOCK), reader->size - offset);
	got = reader->read(reader->data, buffer, length, offset);
	if (got < 0)
		return -1;
	return MIN(got, (gssize)length);
}

/* The @n bytes at @offset, from @block (read at @block_offset, @block_length
 * bytes) when it holds them, else read. */
static gboolean
bytes_at(
	Reader       *reader,
	const guint8 *block,
	gint64        block_offset,
	gsize         block_length,
	gint64        offset,
	guint8       *out,
	gsize         n
){
	if (offset >= block_offset && offset - block_offset + (gint64)n <= (gint64)block_length) {
		memcpy(out, block + (offset - block_offset), n);
		return TRUE;
	}
	return read_at(reader, out, n, offset) == (gssize)n;
}

/* ── ID3v2 ──────────────────────────────────────────────────────── */

#define ID3V2_HEADER 10

/* The whole tag's length (header, body and a version 4 footer) when @h is
 * a header this rule trusts, else 0.  ffmpeg's own test is looser (any
 * version but 255, any flags); a header it would take and this does not
 * is left to ffprobe's guess. */
static gint64
id3v2_length(
	const guint8 *h,
	gsize         avail
){
	/* The flags each version defines: 2.2 unsynchronisation and
	 * compression; 2.3 adds the extended header and experimental; 2.4
	 * the footer. */
	static const guint8 defined_flags[5] = { 0, 0, 0xc0, 0xe0, 0xf0 };
	gint64 body;

	if (avail < ID3V2_HEADER || memcmp(h, "ID3", 3) != 0)
		return 0;
	if (h[3] < 2 || h[3] > 4 || h[4] == 0xff)
		return 0;
	if ((h[5] & ~defined_flags[h[3]] & 0xff) != 0)
		return 0;
	if (((h[6] | h[7] | h[8] | h[9]) & 0x80) != 0)
		return 0;
	body = ((gint64)h[6] << 21) | ((gint64)h[7] << 14) | ((gint64)h[8] << 7) | (gint64)h[9];
	return ID3V2_HEADER + body + (h[3] == 4 && (h[5] & 0x10) != 0 ? ID3V2_HEADER : 0);
}

/* ── MPEG audio ─────────────────────────────────────────────────── */

/* Kilobits per second: [MPEG-2 or 2.5][layer I, II, III][index]; index 0
 * (free format) and 15 (not allowed) are refused before. */
static const guint16 mpeg_kbps[2][3][15] = {
	{
		{ 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448 },
		{ 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384 },
		{ 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 }
	},
	{
		{ 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256 },
		{ 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
		{ 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 }
	}
};

/* MPEG-1's sample rates; halved for MPEG-2, quartered for 2.5. */
static const guint32 mpeg_rates[3] = { 44100, 48000, 32000 };

/* The fields every frame of one stream shares: sync, version, layer,
 * sample rate (the decoder's own test). */
#define MPEG_SAME_STREAM 0xfffe0c00u

static guint32
be32(const guint8 *b)
{
	return ((guint32)b[0] << 24) | ((guint32)b[1] << 16) | ((guint32)b[2] << 8) | (guint32)b[3];
}

/* The length of the frame whose header is @header, as ffmpeg's decoder
 * reckons it, or 0 when it is not a header. */
static guint
mpeg_frame_length(guint32 header)
{
	guint version = (header >> 19) & 3;	/* 0: 2.5, 1: reserved, 2: 2, 3: 1 */
	guint layer = (header >> 17) & 3;	/* 0: reserved, 1: III, 2: II, 3: I */
	guint bitrate_index = (header >> 12) & 15;
	guint rate_index = (header >> 10) & 3;
	guint padding = (header >> 9) & 1;
	guint64 bitrate;
	guint64 rate;

	if ((header & 0xffe00000u) != 0xffe00000u || version == 1 || layer == 0 || bitrate_index == 0 ||
	    bitrate_index == 15 || rate_index == 3 || (header & 3) == 2)
		return 0;
	bitrate = (guint64)mpeg_kbps[version != 3][3 - layer][bitrate_index] * 1000;
	rate = mpeg_rates[rate_index] >> (version == 3 ? 0 : version == 2 ? 1 : 2);
	if (layer == 3)
		return (guint)((12 * bitrate / rate + padding) * 4);
	if (layer == 2 || version == 3)
		return (guint)(144 * bitrate / rate + padding);
	return (guint)(72 * bitrate / rate + padding);
}

/* ── ADTS ───────────────────────────────────────────────────────── */

#define ADTS_HEADER 7

/* The length of the ADTS frame whose header is @h, or 0 when it is not
 * one. */
static guint
adts_frame_length(const guint8 *h)
{
	guint length;

	/* The sync (12 bits), the MPEG version, layer 0. */
	if (h[0] != 0xff || (h[1] & 0xf6) != 0xf0)
		return 0;
	/* A sample rate of the table (13 to 15 are not). */
	if (((h[2] >> 2) & 0x0f) > 12)
		return 0;
	length = ((guint)(h[3] & 0x03) << 11) | ((guint)h[4] << 3) | ((guint)h[5] >> 5);
	/* At least its own header: 7 bytes, 9 with a CRC. */
	if (length < ((h[1] & 0x01) != 0 ? 7u : 9u))
		return 0;
	return length;
}

/* Whether two ADTS headers have the same fixed part: version, layer,
 * protection, profile, sample rate, channels. */
static gboolean
adts_same_stream(
	const guint8 *a,
	const guint8 *b
){
	return a[1] == b[1] && (a[2] & 0xfd) == (b[2] & 0xfd) && (a[3] & 0xc0) == (b[3] & 0xc0);
}

/* ── The rule ───────────────────────────────────────────────────── */

const gchar *
axis_probe_sniff_read(
	AxisProbeSniffRead read,
	gpointer           data,
	gint64             size
){
	guint8 block[AXIS_PROBE_SNIFF_BLOCK];
	guint8 next[ADTS_HEADER];
	Reader reader;
	gint64 offset = 0;
	gssize got = 0;
	gsize skip = 0;
	guint tags = 0;
	const guint8 *here;
	gsize avail;
	gint64 at;
	guint frame;

	g_return_val_if_fail(read != NULL, NULL);

	reader.read = read;
	reader.data = data;
	reader.size = size;
	reader.reads = 0;

	/* @offset is where @block was read; each pass looks at what starts
	 * there, after a tag's zero padding. */
	for (;;) {
		gint64 length;

		got = read_at(&reader, block, sizeof(block), offset);
		if (got <= 0)
			return NULL;
		skip = 0;
		if (tags > 0) {
			while (skip < (gsize)got && block[skip] == 0)
				skip++;
			if (skip == (gsize)got)
				return NULL;
			/* Too little of the block left to look at: the block
			 * again, from there. */
			if ((gsize)got - skip < AXIS_PROBE_SNIFF_HEAD && (gsize)got == sizeof(block)) {
				offset += (gint64)skip;
				skip = 0;
				got = read_at(&reader, block, sizeof(block), offset);
				if (got <= 0)
					return NULL;
			}
		}
		length = id3v2_length(block + skip, (gsize)got - skip);
		if (length == 0)
			break;
		if (tags == AXIS_PROBE_SNIFF_TAGS_MAX)
			return NULL;
		offset += (gint64)skip;
		/* A tag that says it is larger than the file: left to ffprobe. */
		if (length > size - offset)
			return NULL;
		offset += length;
		tags++;
	}
	if (tags == 0)
		return NULL;

	here = block + skip;
	avail = (gsize)got - skip;
	at = offset + (gint64)skip;

	if (avail >= 4 && (frame = mpeg_frame_length(be32(here))) > 0) {
		guint32 second;

		if (!bytes_at(&reader, block, offset, (gsize)got, at + frame, next, 4))
			return NULL;
		second = be32(next);
		if (mpeg_frame_length(second) > 0 && (second & MPEG_SAME_STREAM) == (be32(here) & MPEG_SAME_STREAM))
			return "mp3";
		return NULL;
	}
	if (avail >= 8 && memcmp(here, "fLaC", 4) == 0 && (here[4] & 0x7f) == 0 && here[5] == 0 && here[6] == 0 &&
	    here[7] == 34)
		return "flac";
	if (avail >= ADTS_HEADER && (frame = adts_frame_length(here)) > 0) {
		if (!bytes_at(&reader, block, offset, (gsize)got, at + frame, next, ADTS_HEADER))
			return NULL;
		if (adts_frame_length(next) > 0 && adts_same_stream(here, next))
			return "aac";
		return NULL;
	}
	return NULL;
}

/* ── Through a descriptor ───────────────────────────────────────── */

static gssize
read_fd(
	gpointer  data,
	guint8   *buffer,
	gsize     length,
	gint64    offset
){
	gint fd = GPOINTER_TO_INT(data);
	gsize have = 0;

	while (have < length) {
		gssize got = pread(fd, buffer + have, length - have, (off_t)(offset + (gint64)have));

		if (got < 0 && errno == EINTR)
			continue;
		if (got < 0)
			return -1;
		if (got == 0)
			break;
		have += (gsize)got;
	}
	return (gssize)have;
}

const gchar *
axis_probe_sniff_format(gint fd)
{
	struct stat st;

	if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
		return NULL;
	return axis_probe_sniff_read(read_fd, GINT_TO_POINTER(fd), (gint64)st.st_size);
}
