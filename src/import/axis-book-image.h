/*
 * axis-book-image.h - what an image inside a book says of itself: its type
 * by its first bytes, its dimensions and its frames, read within bounds
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The reader in the browser serves a book's image only after this reader
 * read it (books, design.md section 6d, "Images"): its first bytes must be
 * those of JPEG (FF D8 FF), PNG (its eight-byte signature), GIF (GIF87a or
 * GIF89a) or WebP (RIFF, then WEBP at byte 8), and its width and height,
 * read from its header, at most AXIS_BOOK_IMAGE_MAX_SIDE a side and
 * AXIS_BOOK_IMAGE_MAX_PIXELS in all: JPEG's frame header, found by walking
 * its segments within AXIS_BOOK_IMAGE_JPEG_WALK bytes and
 * AXIS_BOOK_IMAGE_JPEG_SEGMENTS segments; PNG's IHDR; GIF's logical screen;
 * WebP's VP8, VP8L or VP8X header.  An animated image's frames are counted:
 * a GIF's image descriptors by walking its blocks, an animated WebP's ANMF
 * chunks, and an animated PNG's acTL (which the design does not name; it is
 * counted all the same).  At most AXIS_BOOK_IMAGE_MAX_FRAMES frames, and
 * width times height times frames at most AXIS_BOOK_IMAGE_MAX_FRAME_PIXELS.
 * A frame (a GIF's image descriptor, an animated PNG's fcTL, an animated
 * WebP's ANMF, or the bitstream inside a WebP's extended format) that extends
 * past the width and height counted, its offset included, is refused: the
 * size counted is the largest a decoder would allocate.
 * Anything else, SVG and HTML and a script named .jpg included, is refused.
 *
 * Nothing is decoded: only headers and the lengths of blocks are read.
 * GLib only: in the fuzz library, read by tests/fuzz/fuzz-book-image.c.
 */

#ifndef AXIS_BOOK_IMAGE_H
#define AXIS_BOOK_IMAGE_H

#include <glib.h>

G_BEGIN_DECLS

#define AXIS_BOOK_IMAGE_MAX_BYTES         (10 * 1024 * 1024)	/* an image's entry, inflated */
#define AXIS_BOOK_IMAGE_MAX_SIDE          10000
#define AXIS_BOOK_IMAGE_MAX_PIXELS        G_GUINT64_CONSTANT(40000000)
#define AXIS_BOOK_IMAGE_MAX_FRAMES        1000
#define AXIS_BOOK_IMAGE_MAX_FRAME_PIXELS  G_GUINT64_CONSTANT(400000000)
#define AXIS_BOOK_IMAGE_JPEG_WALK         (1024 * 1024)
#define AXIS_BOOK_IMAGE_JPEG_SEGMENTS     200
/* How much of an image's start is enough for its dimensions (the budget of
 * a page reads no more). */
#define AXIS_BOOK_IMAGE_HEAD_BYTES        (AXIS_BOOK_IMAGE_JPEG_WALK + 64)

typedef enum
{
	AXIS_BOOK_IMAGE_NONE,
	AXIS_BOOK_IMAGE_JPEG,
	AXIS_BOOK_IMAGE_PNG,
	AXIS_BOOK_IMAGE_GIF,
	AXIS_BOOK_IMAGE_WEBP
} AxisBookImageType;

typedef struct
{
	AxisBookImageType type;
	guint32           width;
	guint32           height;
	guint32           frames;	/* 1 for a still image */
	/* The right and bottom edges of the largest frame seen when the whole
	 * image was read (offset included; 0 when none is known).  An image
	 * with a frame past its width or height is refused, so that a passed
	 * image's are never more than width and height. */
	guint32           frame_right;
	guint32           frame_bottom;
} AxisBookImageInfo;

/* The type its first bytes show, or %AXIS_BOOK_IMAGE_NONE. */
AxisBookImageType
axis_book_image_type(
	const guint8 *bytes,
	gsize         length
);

/**
 * axis_book_image_read:
 * @bytes: the whole image (for its frames), or its start (@whole FALSE)
 * @whole: whether @bytes is the whole image: when not, the frames are not
 *   counted (1), and only the type and dimensions are read
 * @info: (out): what it says
 * @problem: (out): why it is refused, a fixed sentence fragment
 *
 * Returns: whether it is an image that passes the checks
 */
gboolean
axis_book_image_read(
	const guint8       *bytes,
	gsize               length,
	gboolean            whole,
	AxisBookImageInfo  *info,
	const gchar       **problem
);

/* "image/jpeg", "image/png", "image/gif" or "image/webp"; %NULL for none. */
const gchar *
axis_book_image_content_type(AxisBookImageType type);

G_END_DECLS

#endif /* AXIS_BOOK_IMAGE_H */
