/*
 * test-probe-sniff.c - the demuxer named for a file that starts with an
 * ID3v2 tag (axis-probe-sniff.h), and ffprobe's command with it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The rule is tested on bytes built here, read through a reader that
 * counts what it is asked for, so that a tag that says it is 256 MiB long
 * needs no such file.  The last tests run the real ffprobe on files made
 * with the test media (axis-test-media.h); without ffmpeg they skip.  No
 * database.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "axis-test-media.h"
#include "axis-test-sandbox.h"
#include "axis-test-storage.h"
#include "probe/axis-probe-describe.h"
#include "probe/axis-probe-model.h"
#include "probe/axis-probe-run.h"
#include "probe/axis-probe-sniff.h"

/* ── A file in memory ───────────────────────────────────────────── */

/* @head from offset 0, @tail from @tail_at, zeros between and after, to
 * @size: a sparse file. */
typedef struct
{
	GByteArray *head;
	GByteArray *tail;
	gint64      tail_at;
	gint64      size;
	guint       reads;
	gsize       largest;
} Fake;

static gssize
fake_read(
	gpointer  data,
	guint8   *buffer,
	gsize     length,
	gint64    offset
){
	Fake *fake = data;
	gsize i;

	fake->reads++;
	fake->largest = MAX(fake->largest, length);
	g_assert_cmpint(offset, >=, 0);
	g_assert_cmpuint(length, <=, AXIS_PROBE_SNIFF_BLOCK);
	for (i = 0; i < length && offset + (gint64)i < fake->size; i++) {
		gint64 at = offset + (gint64)i;

		if (at < (gint64)fake->head->len)
			buffer[i] = fake->head->data[at];
		else if (fake->tail != NULL && at >= fake->tail_at && at < fake->tail_at + (gint64)fake->tail->len)
			buffer[i] = fake->tail->data[at - fake->tail_at];
		else
			buffer[i] = 0;
	}
	return (gssize)i;
}

/* The rule on @bytes as a whole file; the reads it made in *@reads. */
static const gchar *
sniff_bytes(
	GByteArray *bytes,
	guint      *reads
){
	Fake fake;
	const gchar *format;

	memset(&fake, 0, sizeof(fake));
	fake.head = bytes;
	fake.size = bytes->len;
	format = axis_probe_sniff_read(fake_read, &fake, fake.size);
	g_assert_cmpuint(fake.reads, <=, AXIS_PROBE_SNIFF_READS_MAX);
	g_assert_cmpuint(fake.largest, <=, AXIS_PROBE_SNIFF_BLOCK);
	if (reads != NULL)
		*reads = fake.reads;
	return format;
}

/* ── Building files ─────────────────────────────────────────────── */

static void
put(
	GByteArray  *a,
	const void  *bytes,
	gsize        length
){
	g_byte_array_append(a, bytes, (guint)length);
}

static void
put_byte(
	GByteArray *a,
	guint       byte
){
	guint8 b = (guint8)byte;

	g_byte_array_append(a, &b, 1);
}

static void
put_zeros(
	GByteArray *a,
	gsize       n
){
	gsize i;

	for (i = 0; i < n; i++)
		put_byte(a, 0);
}

/* Bytes that look like nothing in particular (the same each time). */
static void
put_noise(
	GByteArray *a,
	gsize       n,
	guint32     seed
){
	g_autoptr(GRand) rand = g_rand_new_with_seed(seed);
	gsize i;

	for (i = 0; i < n; i++)
		put_byte(a, (guint)g_rand_int_range(rand, 0, 256));
}

/* An ID3v2 header: "ID3", @version, revision 0, @flags, the syncsafe
 * @body. */
static void
put_id3_header(
	GByteArray *a,
	guint       version,
	guint       flags,
	guint32     body
){
	put(a, "ID3", 3);
	put_byte(a, version);
	put_byte(a, 0);
	put_byte(a, flags);
	put_byte(a, (body >> 21) & 0x7f);
	put_byte(a, (body >> 14) & 0x7f);
	put_byte(a, (body >> 7) & 0x7f);
	put_byte(a, body & 0x7f);
}

/* A whole tag of @body bytes of noise (and a version 4 footer when its
 * flag is set). */
static void
put_id3_tag(
	GByteArray *a,
	guint       version,
	guint       flags,
	guint32     body
){
	put_id3_header(a, version, flags, body);
	put_noise(a, body, body + version);
	if (version == 4 && (flags & 0x10) != 0) {
		put(a, "3DI", 3);
		put_byte(a, 4);
		put_byte(a, 0);
		put_byte(a, flags);
		put_byte(a, (body >> 21) & 0x7f);
		put_byte(a, (body >> 14) & 0x7f);
		put_byte(a, (body >> 7) & 0x7f);
		put_byte(a, body & 0x7f);
	}
}

/* MPEG audio headers and their frames' lengths. */
#define MPEG1_L3_128   0xfffb9044u	/* 44100 Hz: 417 bytes */
#define MPEG1_L3_128P  0xfffb9244u	/* the same with padding: 418 */
#define MPEG1_L3_320   0xfffbe044u	/* 1044 */
#define MPEG2_L3_64    0xfff38044u	/* 22050 Hz: 208 */
#define MPEG25_L3_32   0xffe34044u	/* 11025 Hz: 208 */
#define MPEG1_L2_192   0xfffda444u	/* 48000 Hz: 576 */
#define MPEG1_L1_384   0xffffc044u	/* 44100 Hz: 416 */

/* @n frames of @header, each @length bytes (header and zeros). */
static void
put_frames(
	GByteArray *a,
	guint32     header,
	gsize       length,
	guint       n
){
	guint i;

	for (i = 0; i < n; i++) {
		put_byte(a, header >> 24);
		put_byte(a, (header >> 16) & 0xff);
		put_byte(a, (header >> 8) & 0xff);
		put_byte(a, header & 0xff);
		put_zeros(a, length - 4);
	}
}

/* "fLaC" and a STREAMINFO block (@type 0, or another to make it wrong). */
static void
put_flac(
	GByteArray *a,
	guint       type
){
	put(a, "fLaC", 4);
	put_byte(a, 0x80 | type);
	put_byte(a, 0);
	put_byte(a, 0);
	put_byte(a, 34);
	put_byte(a, 0x10);	/* smallest block: 4096 */
	put_byte(a, 0x00);
	put_byte(a, 0x10);
	put_byte(a, 0x00);
	put_zeros(a, 30);
}

/* An ADTS header that says @length: AAC LC, two channels, no CRC;
 * @sample_rate_index 4 is 44100 Hz. */
static void
put_adts_header(
	GByteArray *a,
	guint       length,
	guint       sample_rate_index
){
	put_byte(a, 0xff);
	put_byte(a, 0xf1);
	put_byte(a, (1 << 6) | (sample_rate_index << 2));
	put_byte(a, (2 << 6) | ((length >> 11) & 0x03));
	put_byte(a, (length >> 3) & 0xff);
	put_byte(a, ((length & 0x07) << 5) | 0x1f);
	put_byte(a, 0xfc);
}

/* An ADTS frame of @length bytes. */
static void
put_adts(
	GByteArray *a,
	guint       length,
	guint       sample_rate_index
){
	put_adts_header(a, length, sample_rate_index);
	put_zeros(a, length - 7);
}

static GByteArray *
tagged_mp3(void)
{
	GByteArray *a = g_byte_array_new();

	put_id3_tag(a, 3, 0, 3000);
	put_frames(a, MPEG1_L3_128, 417, 8);
	return a;
}

/* ── The rule ───────────────────────────────────────────────────── */

/* Spec: An MP3 behind an ID3v2 tag of each version. */
static void
test_tagged_mp3(void)
{
	static const struct
	{
		guint version;
		guint flags;
	} cases[] = {
		{ 2, 0 }, { 2, 0x80 }, { 3, 0 }, { 3, 0x40 }, { 3, 0xe0 }, { 4, 0 }, { 4, 0x10 }, { 4, 0xf0 }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GByteArray) a = g_byte_array_new();

		put_id3_tag(a, cases[i].version, cases[i].flags, 2000 + i);
		put_frames(a, MPEG1_L3_128, 417, 3);
		g_assert_cmpstr(sniff_bytes(a, NULL), ==, "mp3");
	}
}

/* Each version and layer, by the length of its frames: the second header
 * where the first frame ends, never a byte off. */
static void
test_mpeg_versions_and_layers(void)
{
	static const struct
	{
		guint32 header;
		gsize   length;
	} cases[] = {
		{ MPEG1_L3_128, 417 }, { MPEG1_L3_128P, 418 }, { MPEG1_L3_320, 1044 }, { MPEG2_L3_64, 208 },
		{ MPEG25_L3_32, 208 }, { MPEG1_L2_192, 576 }, { MPEG1_L1_384, 416 }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GByteArray) right = g_byte_array_new();
		g_autoptr(GByteArray) longer = g_byte_array_new();
		g_autoptr(GByteArray) shorter = g_byte_array_new();

		put_id3_tag(right, 3, 0, 500);
		put_frames(right, cases[i].header, cases[i].length, 2);
		g_assert_cmpstr(sniff_bytes(right, NULL), ==, "mp3");

		put_id3_tag(longer, 3, 0, 500);
		put_frames(longer, cases[i].header, cases[i].length + 1, 2);
		g_assert_null(sniff_bytes(longer, NULL));

		put_id3_tag(shorter, 3, 0, 500);
		put_frames(shorter, cases[i].header, cases[i].length - 1, 2);
		g_assert_null(sniff_bytes(shorter, NULL));
	}
}

/* Headers that are not, or a second one of another stream. */
static void
test_mpeg_not_headers(void)
{
	static const guint32 bad[] = {
		0xfffb0044u,	/* free format: no length */
		0xfffbf044u,	/* bit rate 15 */
		0xfffb9c44u,	/* sample rate 3 */
		0xfff99044u,	/* layer 0: an ADTS header then, of length 0 */
		0xffeb9044u,	/* version 1 (reserved) */
		0xfffb9046u,	/* emphasis 2 (reserved) */
		0xff7b9044u,	/* no sync */
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_autoptr(GByteArray) a = g_byte_array_new();

		put_id3_tag(a, 3, 0, 500);
		put_frames(a, bad[i], 417, 3);
		g_assert_null(sniff_bytes(a, NULL));
	}
	/* One frame and the end of the file; one frame and something else. */
	{
		g_autoptr(GByteArray) one = g_byte_array_new();
		g_autoptr(GByteArray) other = g_byte_array_new();
		g_autoptr(GByteArray) rate = g_byte_array_new();

		put_id3_tag(one, 3, 0, 500);
		put_frames(one, MPEG1_L3_128, 417, 1);
		g_assert_null(sniff_bytes(one, NULL));

		put_id3_tag(other, 3, 0, 500);
		put_frames(other, MPEG1_L3_128, 417, 1);
		put(other, "not a frame", 11);
		g_assert_null(sniff_bytes(other, NULL));

		/* The second frame of another sample rate (48000 Hz). */
		put_id3_tag(rate, 3, 0, 500);
		put_frames(rate, MPEG1_L3_128, 417, 1);
		put_frames(rate, 0xfffb9444u, 384, 2);
		g_assert_null(sniff_bytes(rate, NULL));
	}
}

/* Spec: A FLAC behind an ID3v2 tag. */
static void
test_tagged_flac(void)
{
	g_autoptr(GByteArray) a = g_byte_array_new();
	g_autoptr(GByteArray) wrong = g_byte_array_new();
	g_autoptr(GByteArray) cut = g_byte_array_new();

	put_id3_tag(a, 3, 0, 4000);
	put_flac(a, 0);
	g_assert_cmpstr(sniff_bytes(a, NULL), ==, "flac");

	/* The first block must be STREAMINFO, of its size. */
	put_id3_tag(wrong, 3, 0, 4000);
	put_flac(wrong, 4);
	g_assert_null(sniff_bytes(wrong, NULL));

	put_id3_tag(cut, 3, 0, 4000);
	put(cut, "fLaC", 4);
	g_assert_null(sniff_bytes(cut, NULL));
}

/* An ADTS AAC behind an ID3v2 tag: two headers a frame apart, of one
 * stream. */
static void
test_tagged_aac(void)
{
	g_autoptr(GByteArray) a = g_byte_array_new();
	g_autoptr(GByteArray) one = g_byte_array_new();
	g_autoptr(GByteArray) rate = g_byte_array_new();
	g_autoptr(GByteArray) bad_rate = g_byte_array_new();
	g_autoptr(GByteArray) tiny = g_byte_array_new();

	put_id3_tag(a, 4, 0, 100);
	put_adts(a, 371, 4);
	put_adts(a, 360, 4);
	g_assert_cmpstr(sniff_bytes(a, NULL), ==, "aac");

	put_id3_tag(one, 4, 0, 100);
	put_adts(one, 371, 4);
	g_assert_null(sniff_bytes(one, NULL));

	put_id3_tag(rate, 4, 0, 100);
	put_adts(rate, 371, 4);
	put_adts(rate, 360, 3);
	g_assert_null(sniff_bytes(rate, NULL));

	put_id3_tag(bad_rate, 4, 0, 100);
	put_adts(bad_rate, 371, 13);
	put_adts(bad_rate, 360, 13);
	g_assert_null(sniff_bytes(bad_rate, NULL));

	/* A frame shorter than its own header. */
	put_id3_tag(tiny, 4, 0, 100);
	put_adts_header(tiny, 5, 4);
	put_adts(tiny, 360, 4);
	put_adts(tiny, 360, 4);
	g_assert_null(sniff_bytes(tiny, NULL));
}

/* Spec: A file without an ID3v2 tag is left to ffprobe. */
static void
test_untagged(void)
{
	g_autoptr(GByteArray) mp3 = g_byte_array_new();
	g_autoptr(GByteArray) flac = g_byte_array_new();
	g_autoptr(GByteArray) mkv = g_byte_array_new();
	g_autoptr(GByteArray) empty = g_byte_array_new();
	g_autoptr(GByteArray) nine = g_byte_array_new();
	g_autoptr(GByteArray) zeros = g_byte_array_new();
	guint reads = 0;

	put_frames(mp3, MPEG1_L3_128, 417, 8);
	g_assert_null(sniff_bytes(mp3, &reads));
	g_assert_cmpuint(reads, ==, 1);
	put_flac(flac, 0);
	g_assert_null(sniff_bytes(flac, NULL));
	put(mkv, "\x1a\x45\xdf\xa3", 4);
	put_noise(mkv, 5000, 1);
	g_assert_null(sniff_bytes(mkv, &reads));
	g_assert_cmpuint(reads, ==, 1);
	g_assert_null(sniff_bytes(empty, &reads));
	g_assert_cmpuint(reads, ==, 0);
	/* Spec: A file of 9 bytes: shorter than a header. */
	put(nine, "ID3\x03\x00\x00\x00\x00\x00", 9);
	g_assert_cmpuint(nine->len, ==, 9);
	g_assert_null(sniff_bytes(nine, &reads));
	g_assert_cmpuint(reads, ==, 1);
	/* No padding before a first tag. */
	put_zeros(zeros, 10);
	put_id3_tag(zeros, 3, 0, 100);
	put_frames(zeros, MPEG1_L3_128, 417, 3);
	g_assert_null(sniff_bytes(zeros, NULL));
}

/* Headers this rule does not trust: left to ffprobe. */
static void
test_not_a_tag_header(void)
{
	static const guint8 headers[][10] = {
		{ 'I', 'D', '3', 1, 0, 0, 0, 0, 0, 0 },		/* version 1 */
		{ 'I', 'D', '3', 5, 0, 0, 0, 0, 0, 0 },		/* version 5 */
		{ 'I', 'D', '3', 0xff, 0, 0, 0, 0, 0, 0 },
		{ 'I', 'D', '3', 3, 0xff, 0, 0, 0, 0, 0 },	/* revision 255 */
		{ 'I', 'D', '3', 2, 0, 0x20, 0, 0, 0, 0 },	/* a flag 2.2 does not define */
		{ 'I', 'D', '3', 3, 0, 0x10, 0, 0, 0, 0 },	/* 2.3 has no footer */
		{ 'I', 'D', '3', 4, 0, 0x01, 0, 0, 0, 0 },
		{ 'I', 'D', '3', 3, 0, 0, 0x80, 0, 0, 0 },	/* not syncsafe */
		{ 'I', 'D', '3', 3, 0, 0, 0, 0, 0, 0x80 },
		{ 'i', 'd', '3', 3, 0, 0, 0, 0, 0, 0 },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(headers); i++) {
		g_autoptr(GByteArray) a = g_byte_array_new();

		put(a, headers[i], 10);
		put_frames(a, MPEG1_L3_128, 417, 3);
		g_assert_null(sniff_bytes(a, NULL));
	}
}

/* Spec: A tag whose size field lies. */
static void
test_lying_size(void)
{
	g_autoptr(GByteArray) beyond = g_byte_array_new();
	g_autoptr(GByteArray) short_of = g_byte_array_new();
	g_autoptr(GByteArray) exact = g_byte_array_new();
	guint reads = 0;

	/* Larger than the file: one read, and nothing named. */
	put_id3_header(beyond, 3, 0, 0x0fffffff);
	put_frames(beyond, MPEG1_L3_128, 417, 8);
	g_assert_null(sniff_bytes(beyond, &reads));
	g_assert_cmpuint(reads, ==, 1);

	/* Smaller than it is: what follows is the tag's own noise. */
	put_id3_header(short_of, 3, 0, 1000);
	put_noise(short_of, 3000, 7);
	put_frames(short_of, MPEG1_L3_128, 417, 3);
	g_assert_null(sniff_bytes(short_of, NULL));

	/* Exactly the file: nothing after it. */
	put_id3_tag(exact, 3, 0, 1000);
	g_assert_null(sniff_bytes(exact, NULL));
}

/* Spec: A tag followed by something that is not audio. */
static void
test_not_audio_after_the_tag(void)
{
	static const gchar *const others[] = {
		"RIFF\x24\x08\x00\x00WAVEfmt ", "\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR", "MAC \x96\x0f\x00\x00",
		"wvpk\x00\x00\x00\x00", "TAG Made-Up Song", "\x1a\x45\xdf\xa3\x01\x00\x00\x00", "just some words",
		"\xff\xd8\xff\xe0\x00\x10JFIF"
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(others); i++) {
		g_autoptr(GByteArray) a = g_byte_array_new();

		put_id3_tag(a, 3, 0, 2000);
		put(a, others[i], strlen(others[i]) + 1);
		put_noise(a, 3000, i);
		g_assert_null(sniff_bytes(a, NULL));
	}
}

/* Zero padding after a tag: looked through to less than a block. */
static void
test_padding(void)
{
	static const gsize ok[] = { 1, 100, AXIS_PROBE_SNIFF_BLOCK - AXIS_PROBE_SNIFF_HEAD,
	                            AXIS_PROBE_SNIFF_BLOCK - 5, AXIS_PROBE_SNIFF_BLOCK - 1 };
	g_autoptr(GByteArray) block = g_byte_array_new();
	g_autoptr(GByteArray) end = g_byte_array_new();
	guint i;

	for (i = 0; i < G_N_ELEMENTS(ok); i++) {
		g_autoptr(GByteArray) a = g_byte_array_new();

		put_id3_tag(a, 3, 0, 1000);
		put_zeros(a, ok[i]);
		put_frames(a, MPEG1_L3_320, 1044, 3);
		g_assert_cmpstr(sniff_bytes(a, NULL), ==, "mp3");
	}
	put_id3_tag(block, 3, 0, 1000);
	put_zeros(block, AXIS_PROBE_SNIFF_BLOCK);
	put_frames(block, MPEG1_L3_320, 1044, 3);
	g_assert_null(sniff_bytes(block, NULL));

	put_id3_tag(end, 3, 0, 1000);
	put_zeros(end, 100);
	g_assert_null(sniff_bytes(end, NULL));
}

/* Tags in a row, to the bound; and a chain without end. */
static void
test_chained_tags(void)
{
	g_autoptr(GByteArray) endless = g_byte_array_new();
	guint reads = 0;
	guint n;
	guint i;

	for (n = 2; n <= AXIS_PROBE_SNIFF_TAGS_MAX + 1; n++) {
		g_autoptr(GByteArray) a = g_byte_array_new();

		for (i = 0; i < n; i++)
			put_id3_tag(a, 3 + (i % 2), 0, 700 + i);
		put_frames(a, MPEG1_L3_128, 417, 3);
		if (n <= AXIS_PROBE_SNIFF_TAGS_MAX)
			g_assert_cmpstr(sniff_bytes(a, NULL), ==, "mp3");
		else
			g_assert_null(sniff_bytes(a, NULL));
	}
	/* A hundred thousand empty tags. */
	for (i = 0; i < 100000; i++)
		put_id3_header(endless, 3, 0, 0);
	put_frames(endless, MPEG1_L3_128, 417, 3);
	g_assert_null(sniff_bytes(endless, &reads));
	g_assert_cmpuint(reads, <=, AXIS_PROBE_SNIFF_TAGS_MAX + 1);
}

/* Spec: A tag of 256 MiB: a few small reads, far apart; no allocation of
 * its size. */
static void
test_huge_tag(void)
{
	g_autoptr(GByteArray) head = g_byte_array_new();
	g_autoptr(GByteArray) tail = g_byte_array_new();
	const guint32 body = 0x0fffffff;	/* the largest a syncsafe size says */
	Fake fake;

	put_id3_header(head, 3, 0, body);
	put_noise(head, 100000, 3);
	put_frames(tail, MPEG1_L3_128, 417, 4);
	memset(&fake, 0, sizeof(fake));
	fake.head = head;
	fake.tail = tail;
	fake.tail_at = 10 + (gint64)body;
	fake.size = fake.tail_at + tail->len;
	g_assert_cmpint(fake.size, >, 256 * 1024 * 1024);
	g_assert_cmpstr(axis_probe_sniff_read(fake_read, &fake, fake.size), ==, "mp3");
	g_assert_cmpuint(fake.reads, ==, 2);
	g_assert_cmpuint(fake.largest, <=, AXIS_PROBE_SNIFF_BLOCK);

	/* The same tag in a file that ends before it does. */
	memset(&fake, 0, sizeof(fake));
	fake.head = head;
	fake.size = head->len;
	g_assert_null(axis_probe_sniff_read(fake_read, &fake, fake.size));
	g_assert_cmpuint(fake.reads, ==, 1);
}

/* The most reads the rule makes. */
static void
test_most_reads(void)
{
	g_autoptr(GByteArray) a = g_byte_array_new();
	guint reads = 0;
	guint i;

	/* Padding that leaves 5 bytes of the block after each tag: the block
	 * again from there, each time.  Then the bound's last read: the
	 * second ADTS header, 5000 bytes on, beyond the block read at the
	 * first.  (An MPEG frame is never that long: its successor is in the
	 * same block.) */
	put_id3_tag(a, 3, 0, 100);
	for (i = 1; i < AXIS_PROBE_SNIFF_TAGS_MAX; i++) {
		put_zeros(a, AXIS_PROBE_SNIFF_BLOCK - 5);
		put_id3_tag(a, 3, 0, 100);
	}
	put_zeros(a, AXIS_PROBE_SNIFF_BLOCK - 5);
	put_adts(a, 5000, 4);
	put_adts(a, 400, 4);
	g_assert_cmpstr(sniff_bytes(a, &reads), ==, "aac");
	g_assert_cmpuint(reads, ==, AXIS_PROBE_SNIFF_READS_MAX);

	g_byte_array_set_size(a, 0);
	put_id3_tag(a, 3, 0, 100);
	for (i = 1; i < AXIS_PROBE_SNIFF_TAGS_MAX; i++) {
		put_zeros(a, AXIS_PROBE_SNIFF_BLOCK - 5);
		put_id3_tag(a, 3, 0, 100);
	}
	put_zeros(a, AXIS_PROBE_SNIFF_BLOCK - 5);
	put_frames(a, MPEG1_L3_320, 1044, 2);
	g_assert_cmpstr(sniff_bytes(a, &reads), ==, "mp3");
	g_assert_cmpuint(reads, ==, AXIS_PROBE_SNIFF_READS_MAX - 1);

	/* Padding that leaves 20 bytes: no second block, and the second
	 * frame header beyond the one block. */
	g_byte_array_set_size(a, 0);
	put_id3_tag(a, 3, 0, 100);
	put_zeros(a, AXIS_PROBE_SNIFF_BLOCK - 20);
	put_frames(a, MPEG1_L3_320, 1044, 2);
	g_assert_cmpstr(sniff_bytes(a, &reads), ==, "mp3");
	g_assert_cmpuint(reads, ==, 3);
}

/* Whatever the bytes: a bounded look, and one of the four answers. */
static void
test_hostile_bytes(void)
{
	g_autoptr(GByteArray) base = tagged_mp3();
	g_autoptr(GRand) rand = g_rand_new_with_seed(42);
	guint round;

	for (round = 0; round < 20000; round++) {
		g_autoptr(GByteArray) a = g_byte_array_new();
		guint flips = (guint)g_rand_int_range(rand, 1, 8);
		const gchar *format;
		guint i;

		put(a, base->data, base->len);
		for (i = 0; i < flips; i++) {
			guint at = (guint)g_rand_int_range(rand, 0, MIN((gint)a->len, i == 0 ? 16 : (gint)a->len));

			a->data[at] = (guint8)g_rand_int_range(rand, 0, 256);
		}
		if (g_rand_boolean(rand))
			g_byte_array_set_size(a, (guint)g_rand_int_range(rand, 0, (gint)a->len + 1));
		format = sniff_bytes(a, NULL);
		g_assert_true(format == NULL || strcmp(format, "mp3") == 0 || strcmp(format, "flac") == 0 ||
		              strcmp(format, "aac") == 0);
	}
}

/* Through a descriptor: pread only, the offset kept; a regular file only. */
static void
test_descriptor(void)
{
	g_autoptr(GByteArray) a = tagged_mp3();
	g_autofree gchar *dir = axis_test_storage_dir_new();
	g_autofree gchar *path = g_build_filename(dir, "Made-Up Song.mp3", NULL);
	g_autofree gchar *nine = g_build_filename(dir, "Nine.mp3", NULL);
	gint pipes[2];
	gint fd;

	g_assert_true(g_file_set_contents(path, (const gchar *)a->data, (gssize)a->len, NULL));
	fd = open(path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(lseek(fd, 123, SEEK_SET), ==, 123);
	g_assert_cmpstr(axis_probe_sniff_format(fd), ==, "mp3");
	g_assert_cmpint(lseek(fd, 0, SEEK_CUR), ==, 123);
	close(fd);

	g_assert_true(g_file_set_contents(nine, "ID3\x03\x00\x00\x00\x00\x00", 9, NULL));
	fd = open(nine, O_RDONLY | O_CLOEXEC);
	g_assert_null(axis_probe_sniff_format(fd));
	close(fd);

	fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	g_assert_null(axis_probe_sniff_format(fd));
	close(fd);

	g_assert_cmpint(pipe(pipes), ==, 0);
	g_assert_cmpint(write(pipes[1], a->data, 4096), ==, 4096);
	g_assert_null(axis_probe_sniff_format(pipes[0]));
	close(pipes[0]);
	close(pipes[1]);
	g_assert_null(axis_probe_sniff_format(-1));
	axis_test_storage_dir_free(g_steal_pointer(&dir));
}

/* ── The command ────────────────────────────────────────────────── */

/* Spec: The command for an ordinary file is the one it always was. */
static void
test_argv_unchanged(void)
{
	const gchar *prefix[] = { "/usr/bin/ffprobe", NULL };
	const gchar *const streams[] = {
		"/usr/bin/ffprobe", "-v", "error", "-hide_banner", "-protocol_whitelist", "fd", "-format_whitelist",
		axis_probe_format_whitelist(), "-fd", "3", "-threads", "1", "-print_format", "json", "-show_error",
		"-show_format", "-show_streams", "-show_chapters", "-i", "fd:", NULL
	};
	const gchar *const frames[] = {
		"/usr/bin/ffprobe", "-v", "error", "-hide_banner", "-protocol_whitelist", "fd", "-format_whitelist",
		axis_probe_format_whitelist(), "-fd", "3", "-threads", "1", "-print_format", "json", "-show_error",
		"-select_streams", "2", "-show_frames", "-read_intervals", "%+#1", "-show_entries",
		"frame=pix_fmt,color_space,color_primaries,color_transfer,side_data_list", "-i", "fd:", NULL
	};
	g_autoptr(GByteArray) mkv = g_byte_array_new();
	g_auto(GStrv) argv = NULL;
	g_auto(GStrv) frame_argv = NULL;
	guint i;

	/* An ordinary Matroska file names nothing... */
	put(mkv, "\x1a\x45\xdf\xa3\x9f\x42\x86\x81\x01", 9);
	put_noise(mkv, 8000, 5);
	g_assert_null(sniff_bytes(mkv, NULL));
	/* ...and its command is word for word what it was. */
	argv = axis_probe_tool_argv(prefix, FALSE, 0, NULL);
	for (i = 0; streams[i] != NULL; i++)
		g_assert_cmpstr(argv[i], ==, streams[i]);
	g_assert_null(argv[i]);
	frame_argv = axis_probe_tool_argv(prefix, TRUE, 2, NULL);
	for (i = 0; frames[i] != NULL; i++)
		g_assert_cmpstr(frame_argv[i], ==, frames[i]);
	g_assert_null(frame_argv[i]);
}

/* The named demuxer goes before the input, in both calls. */
static void
test_argv_with_format(void)
{
	static const gchar *const names[] = { "mp3", "flac", "aac" };
	const gchar *prefix[] = { "/usr/bin/ffprobe", NULL };
	guint n;

	for (n = 0; n < G_N_ELEMENTS(names); n++) {
		g_auto(GStrv) plain = axis_probe_tool_argv(prefix, FALSE, 0, NULL);
		g_auto(GStrv) named = axis_probe_tool_argv(prefix, FALSE, 0, names[n]);
		g_auto(GStrv) frames = axis_probe_tool_argv(prefix, TRUE, 1, names[n]);
		guint i;
		guint j;

		g_assert_true(axis_probe_format_listed(names[n]));
		g_assert_cmpuint(g_strv_length(named), ==, g_strv_length(plain) + 2);
		/* The same words, with "-f NAME" just after the whitelist. */
		for (i = 0, j = 0; plain[i] != NULL; i++, j++) {
			if (j > 0 && strcmp(named[j - 1], axis_probe_format_whitelist()) == 0) {
				g_assert_cmpstr(named[j], ==, "-f");
				g_assert_cmpstr(named[j + 1], ==, names[n]);
				j += 2;
			}
			g_assert_cmpstr(named[j], ==, plain[i]);
		}
		for (i = 0; frames[i] != NULL && strcmp(frames[i], "-f") != 0; i++)
			;
		g_assert_nonnull(frames[i]);
		g_assert_cmpstr(frames[i + 1], ==, names[n]);
		g_assert_cmpstr(frames[g_strv_length(frames) - 2], ==, "-i");
	}
}

/* Spec: Only a demuxer of the whitelist is ever named. */
static void
test_argv_only_whitelisted(void)
{
	static const gchar *const refused[] = {
		"h263", "concat", "hls", "image2", "lavfi", "", "mp3,concat", "MP3", "mp3 ", "matroska,webm", ",", NULL
	};
	const gchar *prefix[] = { "/usr/bin/ffprobe", NULL };
	guint i;

	for (i = 0; refused[i] != NULL; i++) {
		g_auto(GStrv) argv = axis_probe_tool_argv(prefix, FALSE, 0, refused[i]);
		guint j;

		g_assert_false(axis_probe_format_listed(refused[i]));
		for (j = 0; argv[j] != NULL; j++)
			g_assert_cmpstr(argv[j], !=, "-f");
	}
	g_assert_false(axis_probe_format_listed(NULL));
	g_assert_true(axis_probe_format_listed("matroska"));
	g_assert_true(axis_probe_format_listed("yuv4mpegpipe"));
}

/* ── With the real ffprobe ──────────────────────────────────────── */

/* 1 MiB: how much of a file ffmpeg guesses its container from. */
#define PROBE_WINDOW (1024 * 1024)

static gboolean
media(void)
{
	if (!axis_test_media_available()) {
		g_test_skip("ffmpeg and ffprobe are not installed");
		return FALSE;
	}
	return TRUE;
}

static GByteArray *
clip_bytes(const gchar *name)
{
	g_autofree gchar *path = axis_test_media_path(name);
	gchar *bytes = NULL;
	gsize length = 0;

	g_assert_true(g_file_get_contents(path, &bytes, &length, NULL));
	return g_byte_array_new_take((guint8 *)bytes, length);
}

static gint
open_file(const gchar *path)
{
	gint fd = open(path, O_RDONLY | O_CLOEXEC);

	g_assert_cmpint(fd, >=, 0);
	return fd;
}

/* Spec: An MP3 whose tag ends 1454 bytes before the end of ffmpeg's
 * window is read as the MP3 it is, by the probe's own calls (the
 * conversions' and the disc import's checks). */
static void
test_describe_near_the_window(void)
{
	g_autoptr(GByteArray) audio = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *error = NULL;
	g_autoptr(AxisMediaInfo) info = NULL;
	g_autofree gchar *program = NULL;
	const gchar *prefix[2];
	gint fd;

	if (!media())
		return;
	program = g_find_program_in_path("ffprobe");
	prefix[0] = program;
	prefix[1] = NULL;
	audio = clip_bytes("bare320.mp3");
	axis_test_media_plant_h263(audio->data, audio->len);
	dir = axis_test_storage_dir_new();
	path = g_build_filename(dir, "Near Window.mp3", NULL);
	axis_test_media_write_id3v2(path, PROBE_WINDOW - 1454, audio->data, audio->len);
	fd = open_file(path);
	g_assert_cmpstr(axis_probe_sniff_format(fd), ==, "mp3");
	g_assert_true(axis_probe_describe_fd(prefix, fd, 60000, NULL, &info, &error));
	g_assert_null(error);
	g_assert_cmpstr(info->container, ==, "mp3");
	g_assert_cmpstr(info->audio_codec, ==, "mp3");
	g_assert_cmpint(info->audio_streams, ==, 1);
	g_assert_cmpint(info->duration_ms, >=, 2900);
	g_assert_cmpint(info->duration_ms, <=, 3100);
	close(fd);
	axis_test_storage_dir_free(g_steal_pointer(&dir));
}

/* ffprobe's report on @path with @format named, or guessed; its error
 * output in *@errors. */
static gchar *
report(
	const gchar  *path,
	const gchar  *format,
	gchar       **errors
){
	g_autofree gchar *program = g_find_program_in_path("ffprobe");
	const gchar *prefix[2];
	g_auto(GStrv) argv = NULL;
	AxisProbeRunSpec spec;
	AxisProbeRunResult result;
	gchar *text;
	gint fd = open_file(path);

	prefix[0] = program;
	prefix[1] = NULL;
	argv = axis_probe_tool_argv(prefix, FALSE, 0, format);
	memset(&spec, 0, sizeof(spec));
	spec.argv = (const gchar *const *)argv;
	spec.fd = fd;
	spec.timeout_ms = 60000;
	spec.output_cap = AXIS_PROBE_OUTPUT_CAP;
	spec.error_cap = AXIS_PROBE_STDERR_CAP;
	spec.memory_limit = AXIS_PROBE_MEMORY_LIMIT;
	spec.sandbox.profile = AXIS_SANDBOX_PROBE;
	spec.sandbox.command = prefix;
	axis_probe_run(&spec, &result);
	close(fd);
	g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_OK);
	text = g_strndup(result.output->len > 0 ? (const gchar *)result.output->data : "", result.output->len);
	*errors = g_strndup(result.errors->len > 0 ? (const gchar *)result.errors->data : "", result.errors->len);
	axis_probe_run_result_clear(&result);
	return text;
}

/* An error output without the addresses ffmpeg prints ("[mp3 @ 0x...]"). */
static gchar *
without_addresses(const gchar *text)
{
	GString *kept = g_string_new(NULL);
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		g_string_append_c(kept, *p);
		if (p[0] == '0' && p[1] == 'x') {
			g_string_append_c(kept, 'x');
			p += 2;
			while (g_ascii_isxdigit(*p))
				p++;
			p--;
		}
	}
	return g_string_free(kept, FALSE);
}

/* The report without its "probe_score" line: 100 (or 0) when the demuxer
 * is named, ffmpeg's confidence in its guess otherwise. */
static gchar *
without_score(const gchar *text)
{
	g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
	GString *kept = g_string_new(NULL);
	guint i;

	for (i = 0; lines[i] != NULL; i++) {
		if (strstr(lines[i], "\"probe_score\":") == NULL)
			g_string_append_printf(kept, "%s\n", lines[i]);
	}
	return g_string_free(kept, FALSE);
}

/* Spec: Naming the demuxer of an ordinary file changes nothing in what
 * ffprobe reports of it but the score of its guess. */
static void
test_ordinary_files_unchanged(void)
{
	static const struct
	{
		const gchar *clip;
		gsize        tag;	/* an ID3v2.3 tag of this size first; 0: the clip as it is */
		const gchar *format;
	} cases[] = {
		{ "tone.mp3", 0, "mp3" },		/* ffmpeg's own ID3v2.4 tag */
		{ "bare320.mp3", 8192, "mp3" },
		{ "bare320.mp3", 200 * 1024, "mp3" },
		{ "tone2.flac", 4096, "flac" },
		{ "tone.aac", 4096, "aac" },
	};
	g_autofree gchar *dir = NULL;
	guint i;

	if (!media())
		return;
	dir = axis_test_storage_dir_new();
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *path = NULL;
		g_autofree gchar *guessed = NULL;
		g_autofree gchar *named = NULL;
		g_autofree gchar *guessed_errors = NULL;
		g_autofree gchar *named_errors = NULL;
		g_autofree gchar *a = NULL;
		g_autofree gchar *b = NULL;
		gint fd;

		if (cases[i].tag == 0) {
			path = axis_test_media_path(cases[i].clip);
		} else {
			g_autoptr(GByteArray) audio = clip_bytes(cases[i].clip);

			path = g_strdup_printf("%s/%u-%s", dir, i, cases[i].clip);
			axis_test_media_write_id3v2(path, cases[i].tag, audio->data, audio->len);
		}
		fd = open_file(path);
		g_assert_cmpstr(axis_probe_sniff_format(fd), ==, cases[i].format);
		close(fd);
		guessed = report(path, NULL, &guessed_errors);
		named = report(path, cases[i].format, &named_errors);
		g_assert_nonnull(strstr(guessed, "\"format_name\""));
		a = without_score(guessed);
		b = without_score(named);
		if (strcmp(a, b) != 0)
			g_error("%s: named %s, ffprobe reports otherwise than when it guesses:\n%s\n----\n%s", path,
				cases[i].format, guessed, named);
		{
			g_autofree gchar *c = without_addresses(guessed_errors);
			g_autofree gchar *d = without_addresses(named_errors);

			g_assert_cmpstr(c, ==, d);
		}
	}
	axis_test_storage_dir_free(g_steal_pointer(&dir));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	axis_test_sandbox_enforce();

	g_test_add_func("/probe/sniff/tagged-mp3", test_tagged_mp3);
	g_test_add_func("/probe/sniff/mpeg-versions-and-layers", test_mpeg_versions_and_layers);
	g_test_add_func("/probe/sniff/mpeg-not-headers", test_mpeg_not_headers);
	g_test_add_func("/probe/sniff/tagged-flac", test_tagged_flac);
	g_test_add_func("/probe/sniff/tagged-aac", test_tagged_aac);
	g_test_add_func("/probe/sniff/untagged", test_untagged);
	g_test_add_func("/probe/sniff/not-a-tag-header", test_not_a_tag_header);
	g_test_add_func("/probe/sniff/lying-size", test_lying_size);
	g_test_add_func("/probe/sniff/not-audio-after-the-tag", test_not_audio_after_the_tag);
	g_test_add_func("/probe/sniff/padding", test_padding);
	g_test_add_func("/probe/sniff/chained-tags", test_chained_tags);
	g_test_add_func("/probe/sniff/huge-tag", test_huge_tag);
	g_test_add_func("/probe/sniff/most-reads", test_most_reads);
	g_test_add_func("/probe/sniff/hostile-bytes", test_hostile_bytes);
	g_test_add_func("/probe/sniff/descriptor", test_descriptor);
	g_test_add_func("/probe/sniff/argv-unchanged", test_argv_unchanged);
	g_test_add_func("/probe/sniff/argv-with-format", test_argv_with_format);
	g_test_add_func("/probe/sniff/argv-only-whitelisted", test_argv_only_whitelisted);
	g_test_add_func("/probe/sniff/describe-near-the-window", test_describe_near_the_window);
	g_test_add_func("/probe/sniff/ordinary-files-unchanged", test_ordinary_files_unchanged);

	return g_test_run();
}
