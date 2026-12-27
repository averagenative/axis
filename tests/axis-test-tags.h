/*
 * axis-test-tags.h - the tests' own reader of an MP3's ID3v2 tag and a
 * FLAC file's metadata, written apart from Axis's (axis-music-tag-read.c)
 * so that the tests check the tag writer by another hand
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1c's tags.)  It reads well-formed files only and
 * fails the test on anything else, but takes text it cannot decode as no
 * value.  Which keys Axis owns is its own list (design.md section 8, the
 * table), with every field taken to have a value, and the facts of a release
 * that Axis never has (country, ASIN, script, disc id) owned only in a file
 * of another release.  The fuzz target of the writer uses it too.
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
	gchar  *value;	/* the decoded text (its first value), else NULL */
	gchar **values;	/* every value: an ID3v2 text frame's between its
			 * terminators, a comment's one; NULL with no value */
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
 * COMPILATION among them; @other_release: the facts of a release that Axis
 * never has a value for among them). */
gboolean
axis_test_tags_owned(
	const AxisTestTags    *tags,
	const AxisTestTagItem *item,
	gboolean               compilation,
	gboolean               other_release
);

/* Whether the download @in is of another release than the written @out:
 * @out has no release id, or @in has none, or one that is not its 36 bytes
 * exactly as a tagger writes them (in a TXXX of ISO-8859-1 or UTF-8, one
 * NUL after them or none).  (Where Axis reads a release id of another form
 * as its own, this says another release, and owns more than Axis does: the
 * check is the weaker for it, never wrong.) */
gboolean
axis_test_tags_other_release(
	const AxisTestTags *in,
	const AxisTestTags *out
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

/* Every value of every item @id (with @desc), in order, joined by "|";
 * %NULL with none. */
gchar *
axis_test_tags_values(
	const AxisTestTags *tags,
	const gchar        *id,
	const gchar        *desc
);

/*
 * Fails the test unless @out is @in with Axis's tags: the bytes after the
 * tag region the same, byte for byte; every frame (or every metadata block
 * but the padding and the comments, the STREAMINFO block, the vendor and
 * every comment) that Axis does not own the same bytes in the same order;
 * and every padding block of @in, which @out does not keep, all zeros.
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
