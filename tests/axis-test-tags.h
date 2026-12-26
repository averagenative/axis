/*
 * axis-test-tags.h - the tests' own reader of an MP3's ID3v2 tag and a
 * FLAC file's metadata, written apart from Axis's (axis-music-tag-read.c)
 * so that the tests check the tag writer by another hand
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1c's tags.)  It reads well-formed files only and
 * fails the test on anything else.  Which keys Axis owns is its own list
 * (design.md section 8, the table), with every field taken to have a value.
 */

#ifndef AXIS_TEST_TAGS_H
#define AXIS_TEST_TAGS_H

#include <glib.h>

G_BEGIN_DECLS

/* One ID3v2 frame or Vorbis comment as the test reads it. */
typedef struct
{
	gchar  *id;	/* frame id, or comment name as written */
	gchar  *desc;	/* TXXX description or UFID owner, else NULL */
	gchar  *value;	/* the decoded text, else NULL */
	GBytes *bytes;	/* the whole item as it is in the file */
} AxisTestTagItem;

/* A file as the test reads it. */
typedef struct
{
	gboolean   flac;
	guint      version;	/* MP3: 3 or 4, 0 without a tag */
	gsize      region;	/* the tag region's bytes (ID3v2 tag, or "fLaC" and metadata) */
	GPtrArray *items;	/* AxisTestTagItem: frames, or comments */
	GPtrArray *blocks;	/* FLAC: GBytes of each block, its type first and then its body */
	GBytes    *vendor;	/* FLAC: the vendor string, NULL without a comment block */
} AxisTestTags;

AxisTestTags *
axis_test_tags_read(
	const guint8 *data,
	gsize         length
);

void
axis_test_tags_free(AxisTestTags *tags);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisTestTags, axis_test_tags_free)

/* Whether @item is one of the keys Axis owns (@compilation: TCMP and
 * COMPILATION among them). */
gboolean
axis_test_tags_owned(
	const AxisTestTags    *tags,
	const AxisTestTagItem *item,
	gboolean               compilation
);

/* The first value of @id (with @desc for TXXX and UFID, ASCII case
 * ignored), or %NULL. */
const gchar *
axis_test_tags_value(
	const AxisTestTags *tags,
	const gchar        *id,
	const gchar        *desc
);

/* How many items are @id (with @desc). */
guint
axis_test_tags_count(
	const AxisTestTags *tags,
	const gchar        *id,
	const gchar        *desc
);

/*
 * Fails the test unless @out is @in with Axis's tags: the bytes after the
 * tag region the same, byte for byte; every frame (or every metadata block
 * but the padding and the comments, the STREAMINFO block, the vendor and
 * every comment) that Axis does not own the same bytes in the same order.
 */
void
axis_test_tags_assert_kept(
	const guint8 *in,
	gsize         in_length,
	const guint8 *out,
	gsize         out_length,
	gboolean      compilation
);

G_END_DECLS

#endif /* AXIS_TEST_TAGS_H */
